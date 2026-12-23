/**
 * The part of partclone
 *
 * Copyright (c) 2007~ Thomas Tsai <thomas at nchc org tw>
 *
 * partclone.ublkimg — expose a partclone image as a read-only ublk
 * block device: zero-restore random access to an existing image
 * (Phase 1 of the image-mount rework; see TODO.md and
 * image-mount-PHASE0_RESULTS.md).
 *
 * The image is mapped by pcmap.c (design pts 1-3); the block device
 * front end follows libublksrv's demo_null.c structure.
 *
 * Usage:
 *   partclone.ublkimg [-q NR_QUEUES] [-b MAX_IO_BUF_KB] [-d DEV_ID] IMAGE
 * Prints the block device name (/dev/ublkbN) on stdout, then serves
 * until SIGTERM/SIGINT.  Read-only; writes fail with EIO.  Requires
 * root (or CAP_SYS_ADMIN) and kernel >= 6.0 with ublk_drv.
 *
 * Test mode (no root, no kernel module needed):
 *   partclone.ublkimg -T IMAGE REFERENCE_RAW
 * Streams the virtual device through the mapping core in mixed chunk
 * sizes and byte-compares against the reference raw file.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#define _GNU_SOURCE
#include <config.h>
#include <features.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <time.h>
#include <unistd.h>
#include <pthread.h>
#include <signal.h>
#include <getopt.h>
#include <limits.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <poll.h>
#include <termios.h>

#include <ublksrv.h>
#include <ublksrv_utils.h>

/* pcmap.h pulls in partclone.h (and bitmap.h via it); the repo's core
 * headers carry no include guards, so include them exactly once. */
#include "pcmap.h"

/* globals partclone core expects the main program to define */
cmd_opt opt;
image_options img_opt;

static struct pc_map g_map;

/* one-shot mount mode */
static const char *g_mountpoint;
static const char *g_fstype;	/* -t: override mount(8) fs probing */
static volatile sig_atomic_t g_mounted;
/* set only by the signal handler; allows the queue-join timeout */
static volatile sig_atomic_t g_stopping;
/* set when io_handler is leaving; winds the stdin watcher down */
static volatile sig_atomic_t g_done;
static char g_devnode[64];
static dev_t g_mount_dev;

/*
 * Foreground interactive mode: the terminal is put in a light raw
 * mode (no ICANON/ECHO, ISIG kept so Ctrl-C still works) so that Esc
 * or 'q' quits without Enter, and an unmount by someone else stops
 * the daemon like FUSE does.
 */
static struct termios g_saved_tio;
static int g_tio_raw;
static pthread_t g_watch_thread;

static void info_usage(void)
{
    fprintf(stderr, "partclone v%s http://partclone.org\n"
		    "Usage: partclone.ublkimg [options] IMAGE [MOUNTPOINT]\n"
		    "       partclone.ublkimg -T IMAGE REFERENCE_RAW (self-test)\n"
		    "\n"
		    "  IMAGE [MOUNTPOINT]  attach the image as a read-only ublk block device;\n"
		    "                      with MOUNTPOINT, mount it read-only and serve in\n"
		    "                      the foreground; stop with SIGINT/SIGTERM, Esc or\n"
		    "                      'q' on a tty, or by unmounting the mountpoint\n"
		    "  --detach            daemonize after attaching/mounting; stop with\n"
		    "                      kill -TERM <pid>\n"
		    "  without MOUNTPOINT  attach only, print /dev/ublkbN on stdout\n"
		    "  -t FSTYPE           mount with this filesystem type instead of\n"
		    "                      probing (e.g. -t ntfs-3g); always read-only\n"
		    "  options: -q NR_QUEUES (4), -b MAX_IO_BUF_KB (512), -d DEV_ID\n"
		    "\n"
		    , VERSION);
    exit(1);
}

/* ------------------------------------------------------------------ */
/* self-test: no root, no kernel module                                */
/* ------------------------------------------------------------------ */

static int run_selftest(const char *img_path, const char *ref_path)
{
	int fd, ref, ret = 0;
	size_t bufsz = 1 << 20;
	uint8_t *buf, *refbuf;
	unsigned long long off = 0;
	unsigned int seed = 12345;
	unsigned long long mismatches = 0;

	memset(&opt, 0, sizeof(opt));
	opt.debug = 0;
	opt.source = (char *)img_path;
	open_log("/dev/null");

	fd = open(img_path, O_RDONLY);
	if (fd < 0) {
		fprintf(stderr, "partclone.ublkimg: open %s: %s\n", img_path,
			strerror(errno));
		return 1;
	}

	pc_map_open(&g_map, fd, &opt);

	ref = open(ref_path, O_RDONLY);
	if (ref < 0) {
		fprintf(stderr, "partclone.ublkimg: open %s: %s\n", ref_path,
			strerror(errno));
		return 1;
	}

	buf = calloc(1, bufsz);
	refbuf = calloc(1, bufsz);
	if (!buf || !refbuf) {
		fprintf(stderr, "partclone.ublkimg: not enough memory\n");
		return 1;
	}

	while (off < g_map.device_size) {
		size_t len = (size_t)(1 << (9 + seed % 12));
		unsigned long long skew, pos;

		seed = seed * 1103515245 + 12345;
		skew = (seed % 7) * 3;	/* up to 18 bytes misalignment */
		pos = off > skew ? off - skew : off;
		if (pos + len > g_map.device_size)
			len = g_map.device_size - pos;

		ssize_t n = pc_map_read(&g_map, buf, len, pos);

		if (n < 0) {
			fprintf(stderr, "pc_map_read at %llu: %s\n",
				(unsigned long long)pos, strerror((int)-n));
			return 1;
		}
		if ((size_t)n != len) {
			fprintf(stderr, "short pc_map_read at %llu: %zd != %zu\n",
				(unsigned long long)pos, n, len);
			return 1;
		}
		if (pc_pread_full(ref, refbuf, len, pos) >= 0 &&
		    memcmp(buf, refbuf, len)) {
			size_t i;

			for (i = 0; i < len; i++) {
				if (buf[i] != refbuf[i]) {
					fprintf(stderr,
						"MISMATCH at %llu: %02x != %02x\n",
						(unsigned long long)(pos + i),
						buf[i], refbuf[i]);
					mismatches++;
					break;
				}
			}
		}
		off += len;
	}

	printf("partclone.ublkimg self-test: %s (%llu bytes, %llu mismatched chunks)\n",
	       mismatches ? "FAIL" : "PASS",
	       (unsigned long long)g_map.device_size,
	       (unsigned long long)mismatches);
	ret = mismatches ? 1 : 0;

	free(buf);
	free(refbuf);
	pc_map_close(&g_map);
	close(ref);
	close(fd);
	return ret;
}

/* ------------------------------------------------------------------ */
/* ublk plumbing (structure follows ublksrv demo_null.c)               */
/* ------------------------------------------------------------------ */

struct ublkimg_queue_info {
	const struct ublksrv_dev *dev;
	int qid;
	pthread_t thread;
};

static struct ublksrv_ctrl_dev *this_dev;

/* wait for the kernel to expose the device node, ~2 s max */
static int wait_devnode(const char *node)
{
	int i;

	for (i = 0; i < 40; i++) {
		struct stat st;

		if (stat(node, &st) == 0)
			return 0;
		usleep(50000);
	}
	return -1;
}

/* mounted = the mountpoint's st_dev differs from its parent's */
static int is_mountpoint(const char *mpt)
{
	struct stat a, b;
	char parent[PATH_MAX];

	snprintf(parent, sizeof(parent), "%s/..", mpt);
	if (stat(mpt, &a) == -1 || stat(parent, &b) == -1)
		return 0;
	return a.st_dev != b.st_dev;
}

/* create the mountpoint if it does not exist; error on non-directory */
static int ensure_mountpoint(const char *mpt)
{
	struct stat st;

	if (stat(mpt, &st) == 0)
		return S_ISDIR(st.st_mode) ? 0 : (errno = ENOTDIR, -1);
	return mkdir(mpt, 0755);
}

/* /bin/mount so libmount probes the filesystem type from the device */
static int pc_exec_mount(const char *devnode, const char *mpt)
{
	/*
	 * exec(1) /bin/mount rather than mount(2): libmount probes the
	 * filesystem type from the device superblock, and for FUSE
	 * filesystems it runs the type's mount helper with its own
	 * handshake, which mount(2) cannot do.  The mount is always
	 * read-only, and so is the device at the block layer.
	 */
	pid_t pid = fork();
	int st;

	if (pid < 0)
		return -1;
	if (pid == 0) {
		if (g_fstype)
			execl("/bin/mount", "mount", "-t", g_fstype,
			      "-o", "ro", devnode, mpt, (char *)NULL);
		else
			execl("/bin/mount", "mount",
			      "-o", "ro", devnode, mpt, (char *)NULL);
		_exit(127);
	}
	if (waitpid(pid, &st, 0) < 0)
		return -1;
	if (!WIFEXITED(st) || WEXITSTATUS(st) != 0) {
		errno = EINVAL;
		return -1;
	}
	return 0;
}

/*
 * signal-handler-safe unmount: the device is read-only, so no dirty
 * data exists and a lazy detach is always safe — and it never blocks
 * on the filesystem's failed-journal-write retry loops like a plain
 * umount(2) would.
 */
static void do_umount(void)
{
	if (!g_mounted)
		return;
	umount2(g_mountpoint, MNT_DETACH);
	g_mounted = 0;
}

static void sig_handler(int sig)
{
	static const char msg[] = "partclone.ublkimg: stopping\n";

	g_stopping = 1;
	if (write(2, msg, sizeof(msg) - 1)) { /* silence warn-unused-result */ }
	do_umount();
	ublksrv_ctrl_stop_dev(this_dev);
	(void)sig;
}

static void restore_termios(void)
{
	if (g_tio_raw)
		tcsetattr(STDIN_FILENO, TCSANOW, &g_saved_tio);
	g_tio_raw = 0;
}

/* request a stop from a worker thread: reuse the signal path */
static void request_stop(const char *why)
{
	if (g_done || g_stopping)
		return;
	fprintf(stderr, "partclone.ublkimg: %s\n", why);
	kill(getpid(), SIGINT);
}

/*
 * Watch stdin (tty) and the mountpoint while serving:
 *  - Esc or 'q'          -> stop (foreground interactive quit)
 *  - mountpoint unmounted -> stop (FUSE-like auto exit)
 * EOF on stdin does NOT stop — daemon mode redirects stdin to
 * /dev/null and scriptability must not be broken.
 */
static void *stdin_watch_fn(void *arg)
{
	while (!g_stopping && !g_done) {
		struct pollfd pfd = { .fd = STDIN_FILENO, .events = POLLIN };
		struct stat st;
		uint8_t buf[16];
		ssize_t n;

		if (g_mount_dev) {
			if (stat(g_mountpoint, &st) == 0) {
				if (st.st_dev != g_mount_dev) {
					request_stop("mountpoint no longer mounted, stopping");
					break;
				}
			} else if (errno == ENOENT) {
				request_stop("mountpoint removed, stopping");
				break;
			}
		}
		if (poll(&pfd, 1, 500) <= 0)
			continue;
		n = read(STDIN_FILENO, buf, sizeof(buf));
		if (n <= 0) {
			/*
			 * EOF or empty read (stdin may be /dev/null):
			 * pace the loop so the mountpoint check above
			 * runs every ~500 ms instead of spinning.
			 */
			struct timespec ts = { 0, 500 * 1000 * 1000 };

			nanosleep(&ts, NULL);
			continue;
		}
		if (buf[0] == 0x1b) {
			/* lone Esc stops; a key escape sequence does not */
			if (n > 1)
				continue;
			if (poll(&pfd, 1, 50) > 0 &&
			    read(STDIN_FILENO, buf, sizeof(buf)) > 0)
				continue;
			request_stop("Esc pressed, stopping");
			break;
		}
		if (buf[0] == 'q' || buf[0] == 'Q') {
			request_stop("q pressed, stopping");
			break;
		}
	}
	return NULL;
}

static void *ublkimg_io_handler_fn(void *data)
{
	struct ublkimg_queue_info *info = data;
	const struct ublksrv_dev *dev = info->dev;
	const struct ublksrv_ctrl_dev *cdev = ublksrv_get_ctrl_dev(dev);
	const struct ublksrv_queue *q;

	ublk_json_write_queue_info(cdev, info->qid, ublksrv_gettid());
	ublk_tgt_store_dev_data(dev);

	q = ublksrv_queue_init(dev, info->qid, NULL);
	if (!q) {
		fprintf(stderr, "partclone.ublkimg: queue %d init failed\n",
			info->qid);
		return NULL;
	}

	do {
		if (ublksrv_process_io(q) < 0)
			break;
	} while (1);

	ublksrv_queue_deinit(q);
	return NULL;
}

static int ublkimg_io_handler(struct ublksrv_ctrl_dev *ctrl_dev)
{
	const struct ublksrv_ctrl_dev_info *dinfo =
		ublksrv_ctrl_get_dev_info(ctrl_dev);
	const struct ublksrv_dev *dev;
	struct ublkimg_queue_info *infos;
	void *thread_ret;
	int ret, i;

	infos = calloc(sizeof(*infos), dinfo->nr_hw_queues);
	if (!infos)
		return -ENOMEM;

	dev = ublksrv_dev_init(ctrl_dev);
	if (!dev) {
		free(infos);
		return -ENOMEM;
	}

	for (i = 0; i < dinfo->nr_hw_queues; i++) {
		infos[i].dev = dev;
		infos[i].qid = i;
		pthread_create(&infos[i].thread, NULL,
			       ublkimg_io_handler_fn, &infos[i]);
	}

	struct ublk_params p = {
		.types = UBLK_PARAM_TYPE_BASIC,
		.basic = {
			.logical_bs_shift	= 9,
			.physical_bs_shift	= 12,
			.io_opt_shift		= 12,
			.io_min_shift		= 9,
			.max_sectors		= dinfo->max_io_buf_bytes >> 9,
			.dev_sectors		= (g_map.device_size + 511) >> 9,
			.attrs			= UBLK_ATTR_READ_ONLY,
		},
	};
	ublk_json_write_params(ctrl_dev, &p);
	ret = ublksrv_ctrl_set_params(ctrl_dev, &p);
	if (ret)
		fprintf(stderr, "partclone.ublkimg: set params failed %d (%s)\n",
			ret, strerror(-ret));

	ret = ublksrv_ctrl_start_dev(ctrl_dev, getpid());
	if (ret < 0) {
		fprintf(stderr, "partclone.ublkimg: start_dev failed %d (%s)\n",
			ret, strerror(-ret));
		ublksrv_ctrl_stop_dev(ctrl_dev);
		goto out;
	}

	ublksrv_ctrl_get_info(ctrl_dev);
	ublk_ctrl_dump(ctrl_dev);

	snprintf(g_devnode, sizeof(g_devnode), "/dev/ublkb%d", dinfo->dev_id);
	if (wait_devnode(g_devnode) < 0) {
		fprintf(stderr, "partclone.ublkimg: %s did not appear\n",
			g_devnode);
		ublksrv_ctrl_stop_dev(ctrl_dev);
		ret = -ENODEV;
		goto out;
	}

	if (g_mountpoint) {
		if (ensure_mountpoint(g_mountpoint) < 0) {
			fprintf(stderr,
				"partclone.ublkimg: mountpoint %s unusable: %s\n",
				g_mountpoint, strerror(errno));
			ublksrv_ctrl_stop_dev(ctrl_dev);
			ret = -EINVAL;
			goto out;
		}
		if (pc_exec_mount(g_devnode, g_mountpoint) < 0) {
			fprintf(stderr,
				"partclone.ublkimg: mount %s at %s failed\n",
				g_devnode, g_mountpoint);
			ublksrv_ctrl_stop_dev(ctrl_dev);
			ret = -EINVAL;
			goto out;
		}
		g_mounted = 1;
		{
			struct stat st;

			if (stat(g_mountpoint, &st) == 0)
				g_mount_dev = st.st_dev;
		}
		fprintf(stderr,
			"partclone.ublkimg: %s mounted at %s (read-only)\n",
			g_devnode, g_mountpoint);
	}

	fprintf(stdout, "%s\n", g_devnode);
	fflush(stdout);

out:
	for (i = 0; i < dinfo->nr_hw_queues; i++) {
		/*
		 * While serving, block here until the thread exits —
		 * that only happens after STOP_DEV.  Only once we are
		 * stopping may a join time out: with no IO in flight a
		 * libublksrv queue thread can linger blocked in
		 * io_uring_enter for up to UBLKSRV_IO_IDLE_SECS (20 s)
		 * after STOP_DEV, and the process must still be gone
		 * promptly after Ctrl-C (STOP_DEV already froze and
		 * deleted the device, so bailing is safe).
		 */
		for (;;) {
			struct timespec ts;

			clock_gettime(CLOCK_REALTIME, &ts);
			ts.tv_sec += 3;
			if (pthread_timedjoin_np(infos[i].thread,
						 &thread_ret, &ts) == 0)
				break;
			if (g_stopping) {
				fprintf(stderr,
					"partclone.ublkimg: queue %d did not stop, exiting\n",
					i);
				restore_termios();
				_exit(0);
			}
		}
	}

	ublksrv_dev_deinit(dev);
	free(infos);
	return ret;
}

static int ublkimg_init_tgt(struct ublksrv_dev *dev, int type, int argc,
			    char *argv[])
{
	const struct ublksrv_ctrl_dev *cdev = ublksrv_get_ctrl_dev(dev);
	const struct ublksrv_ctrl_dev_info *info =
		ublksrv_ctrl_get_dev_info(cdev);
	struct ublksrv_tgt_info *tgt = &dev->tgt;
	struct ublksrv_tgt_base_json tgt_json = {
		.type = type,
	};

	strcpy(tgt_json.name, "partclone");
	tgt_json.dev_size = tgt->dev_size = g_map.device_size;
	tgt->tgt_ring_depth = info->queue_depth;
	tgt->nr_fds = 0;

	ublk_json_write_dev_info(cdev);
	ublk_json_write_target_base(cdev, &tgt_json);
	return 0;
}

static int ublkimg_handle_io_async(const struct ublksrv_queue *q,
				   const struct ublk_io_data *data)
{
	const struct ublksrv_io_desc *iod = data->iod;
	ssize_t n;

	if (ublksrv_get_op(iod) != UBLK_IO_OP_READ) {
		ublksrv_complete_io(q, data->tag, -EIO);
		return 0;
	}

	n = pc_map_read(&g_map, (void *)iod->addr,
			(size_t)iod->nr_sectors << 9,
			(uint64_t)iod->start_sector << 9);
	ublksrv_complete_io(q, data->tag, n);
	return 0;
}

static struct ublksrv_tgt_type ublkimg_tgt_type = {
	.name		= "partclone",
	.init_tgt	= ublkimg_init_tgt,
	.handle_io_async = ublkimg_handle_io_async,
};

int main(int argc, char *argv[])
{
	struct ublksrv_dev_data data = {
		.dev_id		= -1,
		.max_io_buf_bytes = 512 << 10,
		.nr_hw_queues	= 4,
		.queue_depth	= DEF_QD,
		.tgt_type	= "partclone",
		.tgt_ops	= &ublkimg_tgt_type,
		.run_dir	= ublksrv_get_pid_dir(),
		.flags		= 0,
	};
	struct ublksrv_ctrl_dev *dev;
	int dfr, r, optc, detach = 0;
	static const struct option longopts[] = {
		{ "queues",	1,	NULL, 'q' },
		{ "bufkb",	1,	NULL, 'b' },
		{ "dev-id",	1,	NULL, 'd' },
		{ "detach",	0,	NULL, 'D' },
		{ "fstype",	1,	NULL, 't' },
		{ NULL }
	};

	/* initialise the global opt before any log_mesg() call */
	memset(&opt, 0, sizeof(opt));
	opt.debug = 0;
	opt.logfile = "/var/log/partclone.log";

	if (argc == 4 && !strcmp(argv[1], "-T"))
		return run_selftest(argv[2], argv[3]);

	while ((optc = getopt_long(argc, argv, "q:b:d:Dt:", longopts, NULL)) != -1) {
		switch (optc) {
		case 'q': data.nr_hw_queues = atoi(optarg); break;
		case 'b': data.max_io_buf_bytes = atoi(optarg) << 10; break;
		case 'd': data.dev_id = atoi(optarg); break;
		case 'D': detach = 1; break;
		case 't': g_fstype = optarg; break;
		default: info_usage();
		}
	}
	if (optind >= argc)
		info_usage();
	if (optind + 2 < argc)
		info_usage();

	opt.source = argv[optind];
	if (optind + 1 < argc)
		g_mountpoint = argv[optind + 1];
	open_log(opt.logfile);

	dfr = open(opt.source, O_RDONLY);
	if (dfr < 0)
		log_mesg(0, 1, 1, opt.debug, "open image %s failed: %s\n",
			 opt.source, strerror(errno));

	pc_map_open(&g_map, dfr, &opt);
	fprintf(stderr,
		"partclone.ublkimg: %s\n  fs=%.15s device_size=%llu block_size=%u blocks=%llu used=%llu data_at=%llu\n",
		opt.source, g_map.fs_info.fs,
		(unsigned long long)g_map.device_size, g_map.block_size,
		(unsigned long long)g_map.totalblock,
		(unsigned long long)g_map.fs_info.usedblocks,
		(unsigned long long)g_map.data_offset);

	/* libublksrv stores a per-dev pid file under ublksrv_get_pid_dir()
	 * (default /run/ublksrvd) and fails dev_init with ENOENT if the
	 * directory does not exist */
	{
		const char *dir = ublksrv_get_pid_dir();

		if (mkdir(dir, 01777) && errno != EEXIST)
			log_mesg(0, 1, 1, opt.debug, "mkdir %s failed: %s\n",
				 dir, strerror(errno));
	}

	if (signal(SIGTERM, sig_handler) == SIG_ERR ||
	    signal(SIGINT, sig_handler) == SIG_ERR)
		log_mesg(0, 1, 1, opt.debug, "signal failed: %s\n",
			 strerror(errno));

	dev = ublksrv_ctrl_init(&data);
	if (!dev)
		log_mesg(0, 1, 1, opt.debug, "ublksrv_ctrl_init failed: %s\n",
			 strerror(errno));
	this_dev = dev;

	if (ublksrv_ctrl_add_dev(dev) < 0)
		log_mesg(0, 1, 1, opt.debug, "can't add ublk device\n");

	r = ublksrv_ctrl_get_affinity(dev);
	if (r < 0)
		log_mesg(0, 1, 1, opt.debug, "get_affinity failed: %d (%s)\n",
			 r, strerror(-r));

	if (detach) {
		const struct ublksrv_ctrl_dev_info *dinfo =
			ublksrv_ctrl_get_dev_info(dev);
		char node[64];
		pid_t child = fork();
		int i, ok = 0;

		if (child < 0)
			log_mesg(0, 1, 1, opt.debug, "fork failed: %s\n",
				 strerror(errno));
		if (child > 0) {
			/* parent: report once the device/mount is up */
			snprintf(node, sizeof(node), "/dev/ublkb%d",
				 dinfo->dev_id);
			for (i = 0; i < 100; i++) {
				int st;

				if (waitpid(child, &st, WNOHANG) == child) {
					fprintf(stderr,
						"partclone.ublkimg: daemon exited before mounting\n");
					return EXIT_FAILURE;
				}
				if (g_mountpoint ? is_mountpoint(g_mountpoint)
						 : (wait_devnode(node) == 0)) {
					ok = 1;
					break;
				}
				usleep(50000);
			}
			if (!ok) {
				fprintf(stderr,
					"partclone.ublkimg: timed out waiting for %s\n",
					g_mountpoint ? g_mountpoint : node);
				kill(child, SIGTERM);
				waitpid(child, NULL, 0);
				return EXIT_FAILURE;
			}
			if (g_mountpoint)
				printf("partclone.ublkimg: %s mounted at %s (pid %d, stop: kill -TERM %d)\n",
				       node, g_mountpoint, child, child);
			else
				printf("partclone.ublkimg: %s (pid %d, stop: kill -TERM %d)\n",
				       node, child, child);
			fflush(stdout);
			return EXIT_SUCCESS;
		}
		/* child becomes the daemon */
		setsid();
		freopen("/dev/null", "r", stdin);
		freopen("/dev/null", "w", stdout);
		freopen("/dev/null", "w", stderr);
	} else if (!detach) {
		/*
		 * Foreground with a mountpoint: quit on Esc/q (tty
		 * only), and stop when the mountpoint is unmounted
		 * (any stdin — FUSE mounts do the same regardless of
		 * interactivity).  Keep ISIG so Ctrl-C still works.
		 */
		if (g_mountpoint && isatty(STDIN_FILENO)) {
			struct termios tio;

			if (tcgetattr(STDIN_FILENO, &tio) == 0) {
				g_saved_tio = tio;
				tio.c_lflag &= ~(ICANON | ECHO);
				tio.c_cc[VMIN] = 0;
				tio.c_cc[VTIME] = 0;
				if (tcsetattr(STDIN_FILENO, TCSANOW, &tio) == 0) {
					g_tio_raw = 1;
					atexit(restore_termios);
				}
			}
		}
		if (g_mountpoint &&
		    pthread_create(&g_watch_thread, NULL,
				   stdin_watch_fn, NULL))
			g_watch_thread = pthread_self();
	}

	r = ublkimg_io_handler(dev);
	if (r < 0)
		log_mesg(0, 1, 1, opt.debug, "io_handler failed: %d (%s)\n",
			 r, strerror(-r));

	/* serving is over: let the stdin watcher wind down, then reap it */
	g_done = 1;
	if (g_tio_raw && !pthread_equal(g_watch_thread, pthread_self()))
		pthread_join(g_watch_thread, NULL);

	ublksrv_ctrl_del_dev(dev);
	ublksrv_ctrl_deinit(dev);
	close_log();
	return EXIT_SUCCESS;
}

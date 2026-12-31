/**
 * The main program of partclone 
 *
 * Copyright (c) 2007~ Thomas Tsai <thomas at nchc org tw>
 *
 * clone/restore partition to a image, device or stdout.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include <config.h>
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#ifndef _LARGEFILE64_SOURCE
#define _LARGEFILE64_SOURCE
#endif
#include <errno.h>
#include <features.h>
#include <fcntl.h>
#include <malloc.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <stdio.h>
#include <stdlib.h>
#ifdef MEMTRACE
#include <mcheck.h>
#endif
#include <stdint.h>
#include <stdarg.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <stdatomic.h>
#include <assert.h>
#include <dirent.h>
#include <limits.h>
#include <time.h>
#include "ptc-i18n.h"
#include "ptc-runtime.h"

/**
 * progress.h - only for progress bar
 */
#include "progress.h"

void *thread_update_pui(void *arg);
/// progress_bar structure defined in progress.h
progress_bar prog;
/// progress counters: written by the main thread in the data loops and
/// read by thread_update_pui() without a lock, so they must be atomic
/// (TSan flags the unlocked sharing; 32-bit builds could also observe
/// torn unsigned long long values)
_Atomic unsigned long long copied;
_Atomic unsigned long long block_id;
_Atomic int done;

#include "partclone.h"
#include "json_status.h"
#include "engine.h"

/// cmd_opt structure defined in partclone.h
cmd_opt opt;

#include "checksum.h"

/// fs option
#include "fs_common.h"
/// cmd_opt structure defined in partclone.h
fs_cmd_opt fs_opt;

/// optional progress callback used by the client API
static ptc_progress_func engine_progress_cb;
static void *engine_progress_data;

/// optional cancellation callback used by the client API
static ptc_cancel_func engine_cancel_cb;
static void *engine_cancel_data;
static int engine_cancelled;

/**
 * engine_poll_cancel - has the caller requested cancellation?
 *
 * Cheap to call between block strips; once set the flag stays set.
 */
static int engine_poll_cancel(void)
{
	ptc_runtime_check_pending();
	if (!engine_cancelled && engine_cancel_cb != NULL &&
	    engine_cancel_cb(engine_cancel_data))
		engine_cancelled = 1;
	return engine_cancelled;
}

/**
 * Report a fatal condition that --force must not bypass and exit.
 *
 * Unlike plain log_mesg(0, 1, 1, ...), which --force downgrades to a
 * warning, some conditions have no legitimate "forced" continuation:
 * a source or image describing zero blocks can only produce an empty
 * image, a silent no-op "success" or an underflowing seek loop
 * (issue #145).
 */
static void fatal_zero_blocks(int debug, const char *reason)
{
	log_mesg(0, 1, 1, debug, _("Error: %s. Refusing to continue; this check cannot be bypassed with --force.\n"), reason);
	close_ncurses();
	fprintf(stderr, _("Partclone fail, please check %s !\n"), opt.logfile);
	exit(1);
}

/**
 * ptc_engine_run - for clone or restore data using an already parsed cmd_opt.
 */
int ptc_engine_run(const ptc_fs_backend *backend, ptc_progress_func progress,
		   ptc_cancel_func cancelled, void *user_data) {
	engine_progress_cb = progress;
	engine_progress_data = user_data;
	engine_cancel_cb = cancelled;
	engine_cancel_data = user_data;
	engine_cancelled = 0;
	done = 0;

#ifdef MEMTRACE
	setenv("MALLOC_TRACE", "partclone_mtrace.log", 1);
	mtrace();
#endif
	char*			source;			/// source data
	char*			target;			/// target data
	int			dfr, dfw;		/// file descriptor for source and target
	int			r_size, w_size;		/// read and write size
	unsigned		cs_size = 0;		/// checksum_size
	int			cs_reseed = 1;
	int			start;
	unsigned long long      stop;		/// start, range, stop number for progress bar
	unsigned long *bitmap = NULL;		/// the point for bitmap data
	int			debug = 0;		/// debug level
	int			tui = 0;		/// text user interface
	int			pui = 0;		/// progress mode(default text)
	
	int			flag;
	int			pres = 0;
	pthread_t		prog_thread;
	void			*p_result;
	struct stat st_dev;
        int                     ret = 0;
        time_t                  now = time(&now);

	const char *const bad_sectors_warning_msg =
		_("*************************************************************************\n"
		  "* WARNING: The disk has bad sectors. This means physical damage on the  *\n"
		  "* disk surface caused by deterioration, manufacturing faults, or        *\n"
		  "* another reason. The reliability of the disk may remain stable or      *\n"
		  "* degrade quickly. Use the --rescue option to efficiently save as much  *\n"
		  "* data as possible!                                                     *\n"
		  "*************************************************************************\n");

	file_system_info fs_info;   /// description of the file system
	image_options    img_opt;

	int target_stdout = 0;

	init_fs_info(&fs_info);
	init_image_options(&img_opt);

	/**
	 * The caller (the command line tool or the PtcClient API) is responsible for
	 * parsing the options into #opt and for selecting the filesystem backend.
	 */

	/**
	 * if "-d / --debug" given
	 * open debug file in "/var/log/partclone.log" for log message 
	 */
	memset(&fs_opt, 0, sizeof(fs_cmd_opt));
	debug = opt.debug;
	fs_opt.debug = debug;
	fs_opt.ignore_fschk = opt.ignore_fschk;
	fs_opt.use_backup_boot = opt.use_backup_boot;

	if ((opt.clone || opt.dd || opt.domain || opt.ddd) && backend == NULL) {
		log_mesg(0, 1, 1, debug, _("No filesystem backend selected for this operation.\n"));
	}

	//if(opt.debug)
	open_log(opt.logfile);

	json_status_init(opt.json_path, &fs_info, &opt);

        struct tm *ptm = gmtime(&now);
        log_mesg(1, 0, 0, debug, "Partclone log start at UTC %s", asctime(ptm));

	/**
	 * using Text User Interface
	 */
	if (opt.ncurses) {
		pui = NCURSES;
		log_mesg(1, 0, 0, debug, "Using Ncurses User Interface mode.\n");
	} else
		pui = TEXT;

	tui = open_pui(pui, opt.fresh);
	if ((opt.ncurses) && (!tui)) {
		opt.ncurses = 0;
		pui = TEXT;
		log_mesg(1, 0, 0, debug, "Open Ncurses User Interface Error.\n");
	}
	ptc_runtime_add_cleanup(ptc_pui_close_hook, (void *)(intptr_t)pui);

	/// print partclone info
	print_partclone_info(opt);

	if (!opt.chkimg) {
		if (geteuid() != 0)
			log_mesg(0, 0, 1, debug, _("You are not logged as root. You may have \"access denied\" errors when working.\n"));
		else
			log_mesg(1, 0, 0, debug, "UID is root.\n");
	}

	/// ignore checksum
	if (opt.ignore_crc)
		log_mesg(1, 0, 1, debug, "Ignore checksum errors\n");

	/**
	 * open source and target
	 * clone mode, source is device and target is image file/stdout
	 * restore mode, source is image file/stdin and target is device
	 * dd mode, source is device and target is device !!not complete
	 */
	source = opt.source;
	target = opt.target;
	log_mesg(1, 0, 0, debug, "source=%s, target=%s \n", source, target);
	dfr = open_source(source, &opt);
	if (dfr == -1) {
		log_mesg(0, 1, 1, debug, _("Error exit\n"));
	}
	ptc_runtime_track_fd(dfr);

	if (!opt.chkimg) {
		dfw = open_target(target, &opt);
		if (opt.blockfile == 0) {
		    if (dfw == -1) {
			log_mesg(0, 1, 1, debug, _("Error exit\n"));
		    }
		}
		if (dfw >= 0)
			ptc_runtime_track_fd(dfw);
		if (strcmp(target, "-") == 0) {
			target_stdout = 1;
		}
	} else {
		dfw = -1;
	}

	/**
	 * get partition information like super block, bitmap from device or image file.
	 */
	if (opt.clone) {

		log_mesg(1, 0, 0, debug, "Initiate image options - version %s\n", IMAGE_VERSION_CURRENT);

		img_opt.checksum_mode = opt.checksum_mode;
		img_opt.checksum_size = get_checksum_size(opt.checksum_mode, opt.debug);
		img_opt.blocks_per_checksum = opt.blocks_per_checksum;
		img_opt.reseed_checksum = opt.reseed_checksum;

		cs_size = img_opt.checksum_size;
		cs_reseed = img_opt.reseed_checksum;

		log_mesg(1, 0, 0, debug, "Initial image hdr - get Super Block from partition\n");
		log_mesg(0, 0, 1, debug, _("Reading Super Block\n"));

		/// get Super Block information from partition
		backend->read_super_blocks(source, &fs_info);

		if (fs_info.totalblock == 0)
			fatal_zero_blocks(debug, "source resolves to zero blocks (device size is zero or unreadable)");

		if (img_opt.checksum_mode != CSM_NONE && img_opt.blocks_per_checksum == 0) {

			const unsigned int buffer_capacity = opt.buffer_size > fs_info.block_size
				? opt.buffer_size / fs_info.block_size : 1; // in blocks

			img_opt.blocks_per_checksum = buffer_capacity;

		}
		log_mesg(1, 0, 0, debug, "%u blocks per checksum\n", img_opt.blocks_per_checksum);

		check_mem_size(fs_info, img_opt, opt);

		/// alloc a memory to store bitmap
		bitmap = pc_alloc_bitmap(fs_info.totalblock);
		if (bitmap == NULL) {
			log_mesg(0, 1, 1, debug, _("%s, %i, not enough memory\n"), __func__, __LINE__);
		}
		ptc_runtime_track_mem(bitmap);

		log_mesg(2, 0, 0, debug, "initial main bitmap pointer %p\n", bitmap);
		log_mesg(1, 0, 0, debug, "Initial image hdr - read bitmap table\n");

		/// read and check bitmap from partition
		log_mesg(0, 0, 1, debug, _("Calculating bitmap... Please wait... \n"));
		backend->read_bitmap(source, fs_info, bitmap, pui);
		update_used_blocks_count(&fs_info, bitmap);

		/* skip check free space while torrent_only on */
		if ((opt.check) && (opt.torrent_only == 0) && (!target_stdout)) {

			unsigned long long needed_space = 0;

			needed_space += sizeof(image_head) + sizeof(file_system_info) + sizeof(image_options);
			needed_space += get_bitmap_size_on_disk(&fs_info, &img_opt, &opt);
			needed_space += cnv_blocks_to_bytes(0, fs_info.usedblocks, fs_info.block_size, &img_opt);

			check_free_space(target, needed_space);
		}

		log_mesg(2, 0, 0, debug, "check main bitmap pointer %p\n", bitmap);
		log_mesg(1, 0, 0, debug, "Writing super block and bitmap...\n");

		if (opt.blockfile == 0) {
			write_image_desc(&dfw, fs_info, img_opt, &opt);
			write_image_bitmap(&dfw, fs_info, img_opt, bitmap, &opt);
		}

		log_mesg(0, 0, 1, debug, _("done!\n"));

	} else if (opt.restore) {

		image_head_v2 img_head;

		log_mesg(1, 0, 0, debug, "restore image hdr - get information from image file\n");
		log_mesg(1, 0, 1, debug, "Reading Super Block\n");

		/// get image information from image file
		load_image_desc(&dfr, &opt, &img_head, &fs_info, &img_opt);
		opt.checksum_mode = img_opt.checksum_mode;
		cs_size = img_opt.checksum_size;
		cs_reseed = img_opt.reseed_checksum;

		check_mem_size(fs_info, img_opt, opt);

		/// alloc a memory to restore bitmap
		bitmap = pc_alloc_bitmap(fs_info.totalblock);
		if (bitmap == NULL) {
			log_mesg(0, 1, 1, debug, _("%s, %i, not enough memory\n"), __func__, __LINE__);
		}
		ptc_runtime_track_mem(bitmap);

		log_mesg(2, 0, 0, debug, "initial main bitmap pointer %p\n", bitmap);
		log_mesg(1, 0, 0, debug, "Initial image hdr - read bitmap table\n");

		/// read and check bitmap from image file
		log_mesg(0, 0, 1, debug, _("Calculating bitmap... Please wait...\n"));
		load_image_bitmap(&dfr, opt, fs_info, img_opt, bitmap, &img_head);

		if (!opt.chkimg) {
			/// check the dest partition size.
			if (target_stdout)
				;
			else if (opt.restore_raw_file)
				check_free_space(target, fs_info.device_size);
			else if ((opt.check) && (opt.blockfile == 0))
				check_size(&dfw, fs_info.device_size);
			else if (opt.blockfile == 1 && opt.torrent_only == 0)
				check_free_space(target, fs_info.usedblocks*fs_info.block_size);
		}

		log_mesg(2, 0, 0, debug, "check main bitmap pointer %p\n", bitmap);
		log_mesg(0, 0, 1, debug, _("done!\n"));

	} else if (opt.dd || opt.domain) {

		log_mesg(1, 0, 0, debug, "Initiate image options - version %s\n", IMAGE_VERSION_CURRENT);
		img_opt.checksum_mode = opt.checksum_mode;
		img_opt.checksum_size = get_checksum_size(opt.checksum_mode, opt.debug);
		img_opt.blocks_per_checksum = opt.blocks_per_checksum;
		img_opt.reseed_checksum = opt.reseed_checksum;
		log_mesg(1, 0, 0, debug, "Initial image hdr - get Super Block from partition\n");
		log_mesg(1, 0, 1, debug, "Reading Super Block\n");

		/// get Super Block information from partition
		backend->read_super_blocks(source, &fs_info);

		if (fs_info.totalblock == 0)
			fatal_zero_blocks(debug, "source resolves to zero blocks (device size is zero or unreadable)");

		check_mem_size(fs_info, img_opt, opt);

		/// alloc a memory to restore bitmap
		bitmap = pc_alloc_bitmap(fs_info.totalblock);
		if (bitmap == NULL) {
			log_mesg(0, 1, 1, debug, _("%s, %i, not enough memory\n"), __func__, __LINE__);
		}
		ptc_runtime_track_mem(bitmap);

		log_mesg(2, 0, 0, debug, "initial main bitmap pointer %p\n", bitmap);
		log_mesg(1, 0, 0, debug, "Initial image hdr - read bitmap table\n");

		/// read and check bitmap from partition
		log_mesg(0, 0, 1, debug, _("Calculating bitmap... Please wait... "));
		backend->read_bitmap(source, fs_info, bitmap, pui);
		update_used_blocks_count(&fs_info, bitmap);

		/// check the dest partition size.
		if (opt.dd && opt.check && !target_stdout) {
		    if (!opt.restore_raw_file)
			check_size(&dfw, fs_info.device_size);
		    else
			check_free_space(target, fs_info.device_size);
		}

		log_mesg(2, 0, 0, debug, "check main bitmap pointer %p\n", bitmap);
		log_mesg(0, 0, 1, debug, _("done!\n"));
	} else if (opt.ddd){

		if (dfr != 0){
		    fs_info.device_size = get_partition_size(&dfr);
		    backend->read_super_blocks(source, &fs_info);
		}else{
		    if (target_stdout) {
			log_mesg(0, 1, 1, debug, _("%s, %i, stdout is not supported\n"), __func__, __LINE__);
		    }
		    if (stat(target, &st_dev) != -1) {
		        if (S_ISBLK(st_dev.st_mode)) 
			    fs_info.device_size = get_partition_size(&dfw);
			else
			    fs_info.device_size = get_free_space(target);
		    } else {
			fs_info.device_size = get_free_space(target);
		    }
		    backend->read_super_blocks(target, &fs_info);
		}
		if (fs_info.totalblock == 0)
			fatal_zero_blocks(debug, "source resolves to zero blocks (device size is zero or unreadable)");
		img_opt.checksum_mode = opt.checksum_mode;
		img_opt.checksum_size = get_checksum_size(opt.checksum_mode, opt.debug);
		img_opt.blocks_per_checksum = opt.blocks_per_checksum;
		check_mem_size(fs_info, img_opt, opt);

		/// alloc a memory to restore bitmap
		bitmap = pc_alloc_bitmap(fs_info.totalblock);
		if (bitmap == NULL) {
			log_mesg(0, 1, 1, debug, _("%s, %i, not enough memory\n"), __func__, __LINE__);
		}
		ptc_runtime_track_mem(bitmap);

		log_mesg(2, 0, 0, debug, "initial main bitmap pointer %p\n", bitmap);
		log_mesg(1, 0, 0, debug, "Initial image hdr - read bitmap table\n");

		/// read and check bitmap from partition
		log_mesg(0, 0, 1, debug, _("Calculating bitmap... Please wait... "));
		backend->read_bitmap(source, fs_info, bitmap, pui);
		update_used_blocks_count(&fs_info, bitmap);

		/// check the dest partition size.
		/* skip check free space while torrent_only on */
		if ((opt.check) && (opt.torrent_only == 0) && (!target_stdout)) {
		    struct stat target_stat;
		    if ((stat(opt.target, &target_stat) != -1) && (strcmp(opt.target, "-") != 0)) {
			if (S_ISBLK(target_stat.st_mode)) 
			    check_size(&dfw, fs_info.device_size);
			else {
			    unsigned long long needed_space = 0;

			    needed_space += sizeof(image_head) + sizeof(file_system_info) + sizeof(image_options);
			    needed_space += get_bitmap_size_on_disk(&fs_info, &img_opt, &opt);
			    needed_space += cnv_blocks_to_bytes(0, fs_info.usedblocks, fs_info.block_size, &img_opt);

			    check_free_space(target, needed_space);

			}
		    }
		}

		log_mesg(2, 0, 0, debug, "check main bitmap pointer %p\n", bitmap);
		log_mesg(0, 0, 1, debug, _("done!\n"));
    
	}

	log_mesg(1, 0, 0, debug, "print image information\n");

	/// print option to log file
	if (debug)
		print_opt(opt);

	print_file_system_info(fs_info, opt);

	/**
	 * initial progress bar
	 */
	start = 0;				/// start number of progress bar
	stop = (fs_info.usedblocks);		/// get the end of progress number, only used block
	log_mesg(1, 0, 0, debug, "Initial Progress bar\n");
	/// Initial progress bar
	if (opt.no_block_detail)
		flag = NO_BLOCK_DETAIL;
	else
		flag = IO;
	progress_init(&prog, start, stop, fs_info.totalblock, flag, fs_info.block_size);
        prog.prog_second = opt.prog_second;
        prog.binary_prefix = opt.binary_prefix;
        if (opt.prog_second)
            strncpy(prog.time_unit, "sec", 4);
	copied = 0;				/// initial number is 0

	/**
	 * thread to print progress
	 */
	pres = pthread_create(&prog_thread, NULL, thread_update_pui, NULL);
	if(pres)
	    log_mesg(0, 1, 1, debug, _("%s, %i, thread create error\n"), __func__, __LINE__);
	else
	    ptc_runtime_track_thread(prog_thread, &done);


	/**
	 * start read and write data between source and destination
	 */
	if (opt.clone) {

		const unsigned long long blocks_total = fs_info.totalblock;
		const unsigned int block_size = fs_info.block_size;
		const unsigned int buffer_capacity = opt.buffer_size > block_size ? opt.buffer_size / block_size : 1; // in blocks
		unsigned char checksum[cs_size];
		unsigned int blocks_in_cs, blocks_per_cs, write_size;
		char *read_buffer = NULL, *write_buffer = NULL;

		// SHA1 for torrent info
		bt_info_t bt;

		blocks_per_cs = img_opt.blocks_per_checksum;

		log_mesg(1, 0, 0, debug, "#\nBuffer capacity = %u, Blocks per cs = %u\n#\n", buffer_capacity, blocks_per_cs);

		write_size = cnv_blocks_to_bytes(0, buffer_capacity, block_size, &img_opt);

                if (opt.read_direct_io == 1){
                    ret = posix_memalign((void **)&read_buffer, BSIZE, (buffer_capacity * block_size));
                    if ( ret < 0 ){
                        log_mesg(0, 1, 1, debug, _("%s, %i, memory for read posix_memalign error\n"), __func__, __LINE__);
                    }
                    memset(read_buffer, 0, (buffer_capacity * block_size));
                } else {
                    read_buffer = (char*)malloc(buffer_capacity * block_size);
                }
                
                write_buffer = (char*)malloc(write_size + cs_size);
		
                if (read_buffer == NULL || write_buffer == NULL) {
			log_mesg(0, 1, 1, debug, _("%s, %i, not enough memory\n"), __func__, __LINE__);
		}
		ptc_runtime_track_mem(read_buffer);
		ptc_runtime_track_mem(write_buffer);

		/// read data from the first block
		if (lseek(dfr, 0, SEEK_SET) == (off_t)-1)
			log_mesg(0, 1, 1, debug, _("source seek ERROR:%s\n"), strerror(errno));

		log_mesg(0, 0, 0, debug, "Total block %llu\n", blocks_total);

		/// start clone partition to image file
		log_mesg(1, 0, 0, debug, "start backup data...\n");

		blocks_in_cs = 0;
		init_checksum(img_opt.checksum_mode, checksum, debug);

		if (opt.blockfile == 1) {
			init_bt_info(&bt, target, block_size, blocks_total);
		}

		block_id = 0;
		do {
		/// scan bitmap
		unsigned long long i, blocks_skip, blocks_read, read_size;
		unsigned int cs_added = 0, write_offset = 0;
		off_t offset;

			if (engine_poll_cancel())
				break;

			/// skip unused blocks
			for (blocks_skip = 0;
			     block_id + blocks_skip < blocks_total &&
			     !pc_test_bit(block_id + blocks_skip, bitmap, fs_info.totalblock);
			     blocks_skip++);
			if (block_id + blocks_skip == blocks_total)
				break;

			if (blocks_skip)
				block_id += blocks_skip;

			/// read blocks
			for (blocks_read = 0;
			     block_id + blocks_read < blocks_total && blocks_read < buffer_capacity &&
			     pc_test_bit(block_id + blocks_read, bitmap, fs_info.totalblock);
			     ++blocks_read);
			if (!blocks_read)
				break;

		offset = (off_t)(block_id * block_size);
		if (lseek(dfr, offset, SEEK_SET) == (off_t)-1)
			log_mesg(0, 1, 1, debug, _("source seek ERROR:%s\n"), strerror(errno));

		/* The last block may be only partially present on the source device
		 * (e.g. the NTFS Boot Record copy after the end of the volume).
		 * Clamp the read at the device boundary and zero-fill the rest. */
		read_size = blocks_read * block_size;
		if (fs_info.device_size > (unsigned long long)offset &&
		    fs_info.device_size < (block_id + blocks_read) * block_size) {
			read_size = fs_info.device_size - offset;
			memset(read_buffer + read_size, 0, (blocks_read * block_size) - read_size);
		}

		r_size = read_all(&dfr, read_buffer, read_size, &opt);
		if (r_size != (int)read_size) {
				if ((r_size == -1) && (errno == EIO)) {
					if (opt.rescue) {
						memset(read_buffer, 0, blocks_read * block_size);
						for (r_size = 0; r_size < blocks_read * block_size; r_size += PART_SECTOR_SIZE)
							rescue_sector(&dfr, offset + r_size, read_buffer + r_size, &opt);
					} else
						log_mesg(0, 1, 1, debug, "%s", bad_sectors_warning_msg);
				} else
					log_mesg(0, 1, 1, debug, _("read error: %s\n"), strerror(errno));
		} else if (read_size < blocks_read * block_size) {
			/* The last block was zero-filled past the device boundary;
			 * account for the padding so the r_size/w_size check below
			 * compares the whole block actually written to the image. */
			r_size = blocks_read * block_size;
		}

		log_mesg(2, 0, 0, debug, "blocks_read = %i\n", blocks_read);

			/// calculate checksum
			if (opt.blockfile == 0) {
				for (i = 0; i < blocks_read; ++i) {

					memcpy(write_buffer + write_offset,
						read_buffer + i * block_size, block_size);

					write_offset += block_size;

					update_checksum(checksum, read_buffer + i * block_size, block_size);

					if (blocks_per_cs > 0 && ++blocks_in_cs == blocks_per_cs) {
					    finalize_checksum(checksum);
					    char* checksum_str = format_checksum(checksum, cs_size);
					    log_mesg(3, 0, 0, debug, "checksum_code = %s \n", checksum_str);
					    free(checksum_str);

						memcpy(write_buffer + write_offset, checksum, cs_size);

						++cs_added;
						write_offset += cs_size;

						blocks_in_cs = 0;
						if (cs_reseed)
							init_checksum(img_opt.checksum_mode, checksum, debug);
					}
				}
			}

			/// write buffer to target
			if (opt.blockfile == 1) {
				update_bt_info(&bt, block_id * block_size, read_buffer,
					       blocks_read * block_size);

				if (opt.torrent_only == 1) {
					w_size = blocks_read * block_size;
				} else {
					w_size = write_block_file(target, read_buffer, blocks_read * block_size, block_id * block_size, &opt);
				}
			} else {
				w_size = write_all(&dfw, write_buffer, write_offset, &opt);
				if (w_size != write_offset)
					log_mesg(0, 1, 1, debug, _("image write ERROR:%s\n"), strerror(errno));
			}

			/// count copied block
			copied += blocks_read;
			log_mesg(2, 0, 0, debug, "copied = %lld\n", copied);

			/// next block
			block_id += blocks_read;

			/// read or write error
			if (r_size + cs_added * cs_size != w_size)
				log_mesg(0, 1, 1, debug, _("read(%i) and write(%i) different\n"), r_size, w_size);

		} while (1);

		if (!engine_cancelled) {
			if (opt.blockfile == 1) {
				torrent_final(&bt.torrent);
			} else {
				if (blocks_in_cs > 0) {

					// Write the checksum for the latest blocks
					log_mesg(1, 0, 0, debug, "Write the checksum for the latest blocks. size = %i\n", cs_size);
					finalize_checksum(checksum);
					char* checksum_str = format_checksum(checksum, cs_size);
					log_mesg(3, 0, 0, debug, "checksum_code = %s \n", checksum_str);
					free(checksum_str);
					w_size = write_all(&dfw, (char*)checksum, cs_size, &opt);
					if (w_size != cs_size)
						log_mesg(0, 1, 1, debug, _("image write ERROR:%s\n"), strerror(errno));
				}
			}
		}

		ptc_runtime_untrack_mem(write_buffer);
		ptc_runtime_untrack_mem(read_buffer);
		free(write_buffer);
		free(read_buffer);

	// check only the size when the image does not contains checksums and does not
	// comes from a pipe
	} else if (opt.chkimg && img_opt.checksum_mode == CSM_NONE
		&& strcmp(opt.source, "-") != 0) {

		/* load_image_desc*() rejects zero-block headers, but --force
		 * downgrades that to a warning; keep the (usedblocks - 1)
		 * arithmetic below from underflowing anyway (issue #145). */
		if (fs_info.usedblocks == 0)
			fatal_zero_blocks(debug, "image contains zero used blocks");

		unsigned long long total_offset = (fs_info.usedblocks - 1) * fs_info.block_size;
		char last_block[fs_info.block_size];
		off_t partial_offset = INT32_MAX;

		while (total_offset) {

			if (engine_poll_cancel())
				break;

			if (partial_offset > total_offset)
				partial_offset = total_offset;

			if (lseek(dfr, partial_offset, SEEK_CUR) == (off_t)-1)
				log_mesg(0, 1, 1, debug, _("source seek ERROR: %s\n"), strerror(errno));

			total_offset -= partial_offset;
		}

		if (read_all(&dfr, last_block, fs_info.block_size, &opt) != fs_info.block_size)
			log_mesg(0, 1, 1, debug, _("ERROR: source image too short\n"));

	} else if (opt.restore) {

		const unsigned long long blocks_total = fs_info.totalblock;
		const unsigned int block_size = fs_info.block_size;
		const unsigned int buffer_capacity = opt.buffer_size > block_size ? opt.buffer_size / block_size : 1; // in blocks
		const unsigned int blocks_per_cs = img_opt.blocks_per_checksum;
		unsigned long long blocks_used = fs_info.usedblocks;
		unsigned int blocks_in_cs, buffer_size, read_offset;
		unsigned char checksum[cs_size];
		char *read_buffer = NULL, *write_buffer = NULL;
		char *empty_buffer = NULL;
		unsigned long long blocks_used_fix = 0, test_block = 0;

		// SHA1 for torrent info
		bt_info_t bt;

		log_mesg(1, 0, 0, debug, "#\nBuffer capacity = %u, Blocks per cs = %u\n#\n", buffer_capacity, blocks_per_cs);

		// fix some super block record incorrect
		for (test_block = 0; test_block < blocks_total; ++test_block)
			if (pc_test_bit(test_block, bitmap, fs_info.totalblock))
				blocks_used_fix++;

		if (blocks_used_fix != blocks_used) {
			blocks_used = blocks_used_fix;
			log_mesg(1, 0, 0, debug, "info: fixed used blocks count\n");
		}
		buffer_size = cnv_blocks_to_bytes(0, buffer_capacity, block_size, &img_opt);

		if (img_opt.image_version != 0x0001)
			read_buffer = (char*)malloc(buffer_size + cs_size);
		else {
			// Allocate more memory in case the image is affected by the 64 bits bug
			read_buffer = (char*)malloc(buffer_size + buffer_capacity * cs_size);
		}
		//write_buffer = (char*)malloc(buffer_capacity * block_size);
		posix_memalign((void**)&write_buffer, BSIZE, buffer_capacity * block_size);
		if (read_buffer == NULL || write_buffer == NULL) {
			log_mesg(0, 1, 1, debug, _("%s, %i, not enough memory\n"), __func__, __LINE__);
		}
		ptc_runtime_track_mem(read_buffer);
		ptc_runtime_track_mem(write_buffer);

		if (target_stdout) {
			empty_buffer = malloc(block_size);
			if (empty_buffer == NULL) {
				log_mesg(0, 1, 1, debug, _("%s, %i, not enough memory\n"), __func__, __LINE__);
				// If opt.force is set, log_mesg does not exit. Avoid NULL
				// pointer dereference in memset below.
				return -1;
			}
			memset(empty_buffer, 0, block_size);
			ptc_runtime_track_mem(empty_buffer);
		}

		if (!opt.chkimg) {
			/// seek to the first
			if (opt.blockfile == 0) {
			    if (skip_bytes(&dfw, empty_buffer, block_size, opt.offset, &opt) != opt.offset){
				log_mesg(0, 1, 1, debug, _("target seek ERROR:%s\n"), strerror(errno));
			    }
			}
		}

		/// start restore image file to partition
		log_mesg(1, 0, 0, debug, "start restore data...\n");

		blocks_in_cs = 0;
		if (!opt.ignore_crc)
			init_checksum(img_opt.checksum_mode, checksum, debug);

		// init SHA1 for torrent info
		if (opt.blockfile == 1) {
			init_bt_info(&bt, target, block_size, blocks_total);
		}

		block_id = 0;
		do {
			unsigned int i;
			unsigned long long blocks_written, blocks_skip;
			unsigned int read_size;
			// max chunk to read using one read(2) syscall
			unsigned int blocks_read = copied + buffer_capacity < blocks_used ?
				buffer_capacity : blocks_used - copied;
			if (!blocks_read)
			    break;
			if (engine_poll_cancel())
			    break;
			if (blocks_read < 0)
			    log_mesg(0, 1, 1, debug, _("blocks_read ERROR: impossible size of blocks_read\n"));

			log_mesg(1, 0, 0, debug, "blocks_read = %d and copied = %lld\n", blocks_read, copied);
			read_size = cnv_blocks_to_bytes(copied, blocks_read, block_size, &img_opt);

			// increase read_size to make room for the oversized checksum
			if (blocks_per_cs && blocks_read < buffer_capacity &&
					(blocks_read % blocks_per_cs) && (blocks_used % blocks_per_cs)) {
				/// it is the last read and there is a partial chunk at the end
				log_mesg(1, 0, 0, debug, "# PARTIAL CHUNK\n");
				read_size += cs_size;
			}

			// read chunk from image
			log_mesg(1, 0, 0, debug, "read more: ");

			r_size = read_all(&dfr, read_buffer, read_size, &opt);
			if (r_size != read_size)
				log_mesg(0, 1, 1, debug, _("read ERROR:%s\n"), strerror(errno));

			// read buffer is the follows:
			// <blocks_per_cs><cs1><blocks_per_cs><cs2>...

			// write buffer should be the following:
			// <block1><block2>...

			read_offset = 0;
			for (i = 0; i < blocks_read; ++i) {

				memcpy(write_buffer + i * block_size,
					read_buffer + read_offset, block_size);

				if (opt.ignore_crc) {
					read_offset += block_size;
					if (++blocks_in_cs == blocks_per_cs){
						read_offset += cs_size;
                                                blocks_in_cs = 0;
                                            }
					continue;
				}

				update_checksum(checksum, read_buffer + read_offset, block_size);

				if (++blocks_in_cs == blocks_per_cs) {

				    unsigned char checksum_orig[cs_size];
				    memcpy(checksum_orig, read_buffer + read_offset + block_size, cs_size);
				    finalize_checksum(checksum);
				    char* checksum_str = format_checksum(checksum, cs_size);
				    char* checksum_orig_str = format_checksum(checksum_orig, cs_size);
				    log_mesg(3, 0, 0, debug, "checksum_code = %s \n", checksum_str);
				    log_mesg(3, 0, 0, debug, "checksum_code.orig = %s \n", checksum_orig_str);
				    free(checksum_str);
				    free(checksum_orig_str);
					if (memcmp(read_buffer + read_offset + block_size, checksum, cs_size)) {
					    log_mesg(0, 1, 1, debug, _("checksum error, block_id=%llu...\n "), block_id + i);
					}

					read_offset += cs_size;

					blocks_in_cs = 0;
					if (cs_reseed)
						init_checksum(img_opt.checksum_mode, checksum, debug);
				}

				read_offset += block_size;
			}
			if (!opt.ignore_crc && blocks_in_cs && blocks_per_cs && blocks_read < buffer_capacity &&
					(blocks_read % blocks_per_cs)) {

			    log_mesg(1, 0, 0, debug, "check latest chunk's checksum covering %u blocks\n", blocks_in_cs);
			    finalize_checksum(checksum);
			    if (memcmp(read_buffer + read_offset, checksum, cs_size)){
				unsigned char checksum_orig[cs_size];
				memcpy(checksum_orig, read_buffer + read_offset, cs_size);
				char* checksum_str = format_checksum(checksum, cs_size);
				char* checksum_orig_str = format_checksum(checksum_orig, cs_size);
				log_mesg(1, 0, 0, debug, "checksum_code = %s \n", checksum_str);
				log_mesg(1, 0, 0, debug, "checksum_code.orig = %s \n", checksum_orig_str);
				free(checksum_str);
				free(checksum_orig_str);
				log_mesg(0, 1, 1, debug, _("checksum error, block_id=%llu...\n "), block_id + i);
			    }

			}


			blocks_written = 0;
			do {
				unsigned int blocks_write = 0;

				/// count bytes to skip
				for (blocks_skip = 0;
				     block_id + blocks_skip < blocks_total &&
				     !pc_test_bit(block_id + blocks_skip, bitmap, fs_info.totalblock);
				     blocks_skip++);

				if (!opt.chkimg) {
					/// skip empty blocks
					if (blocks_write == 0) {
					    if (opt.blockfile == 0 && blocks_skip > 0 && skip_blocks(&dfw, empty_buffer, block_size, blocks_skip, &opt, &block_id) < 0) {
						log_mesg(0, 1, 1, debug, _("target seek ERROR:%s\n"), strerror(errno));
					    } else if (opt.blockfile == 1 && blocks_skip > 0) 
						block_id += blocks_skip; 
					    blocks_skip = 0;
					}
				}
				if (blocks_skip > 0)
				    block_id += blocks_skip;

				/// blocks to write
				for (blocks_write = 0;
				     block_id + blocks_write < blocks_total &&
				     blocks_written + blocks_write < blocks_read &&
				     pc_test_bit(block_id + blocks_write, bitmap, fs_info.totalblock);
				     blocks_write++);

			if (!opt.chkimg) {
			// write blocks
			if (blocks_write > 0) {
				unsigned int write_size = blocks_write * block_size;

				/* The last block may be only partially present on the
				 * source device (e.g. the NTFS Boot Record copy after
				 * the end of the volume); never write past the source
				 * device boundary. */
				if (fs_info.device_size > block_id * block_size &&
				    fs_info.device_size < (block_id + blocks_write) * block_size)
					write_size = fs_info.device_size - block_id * block_size;

			        if (opt.blockfile == 1){
				    update_bt_info(&bt,
						   block_id * block_size,
						   write_buffer +
						   blocks_written *
						   block_size,
						   blocks_write *
						   block_size);

				    if (opt.torrent_only == 1) {
					w_size = blocks_write * block_size;
				    } else {
					w_size = write_block_file(target, write_buffer + blocks_written * block_size,
						blocks_write * block_size, (block_id*block_size), &opt);
				    }
				    write_size = blocks_write * block_size;
				}else{
				    w_size = write_all(&dfw, write_buffer + blocks_written * block_size,
					    write_size, &opt);
				}
				if (w_size != write_size) {
						if (!opt.skip_write_error)
							log_mesg(0, 1, 1, debug, _("write block %llu ERROR:%s\n"), block_id + blocks_written, strerror(errno));
						else
							log_mesg(0, 0, 1, debug, _("skip write block %llu error:%s\n"), block_id + blocks_written, strerror(errno));
					}
				}
			}

				blocks_written += blocks_write;
				block_id += blocks_write;
				copied += blocks_write;
			} while (blocks_written < blocks_read);

		} while(1);

		// finish SHA1 for torrent info
		if (opt.blockfile == 1 && !engine_cancelled) {
			torrent_final(&bt.torrent);
		}
		ptc_runtime_untrack_mem(read_buffer);
		ptc_runtime_untrack_mem(write_buffer);
		free(read_buffer);
		free(write_buffer);
		if (empty_buffer) {
		    if (engine_cancelled) {
			ptc_runtime_untrack_mem(empty_buffer);
			free(empty_buffer);
		    } else {
		    if (block_id < blocks_total && skip_blocks(&dfw, empty_buffer, block_size, blocks_total - block_id, &opt, &block_id) < 0) {
			log_mesg(0, 0, 1, debug, _("target seek ERROR:%s\n"), strerror(errno));
		    }
		    if (block_id * block_size < fs_info.device_size && skip_bytes(&dfw, empty_buffer, block_size, fs_info.device_size - block_id * block_size, &opt) != fs_info.device_size - block_id * block_size) {
			log_mesg(0, 0, 1, debug, _("target seek ERROR:%s\n"), strerror(errno));
		    }
		    ptc_runtime_untrack_mem(empty_buffer);
		    free(empty_buffer);
		    }
		}

		if (!opt.chkimg && !engine_cancelled) {
			/// restore_raw_file option
			if (opt.restore_raw_file && !pc_test_bit(blocks_total - 1, bitmap, fs_info.totalblock)) {
			    if (ftruncate(dfw, (off_t)fs_info.device_size) == -1){
				log_mesg(0, 0, 1, debug, _("ftruncate ERROR:%s\n"), strerror(errno));
			    }
			    log_mesg(1, 0, 0, debug, "ftruncate:%llu\n", (off_t)fs_info.device_size);
			}
		}

	} else if (opt.dd) {

		char *buffer = NULL;
		char *empty_buffer = NULL;
		int block_size = fs_info.block_size;
		unsigned long long blocks_total = fs_info.totalblock;
		int buffer_capacity = block_size < opt.buffer_size ? opt.buffer_size / block_size : 1;

                if ((opt.read_direct_io == 1) || (opt.write_direct_io == 1)){
                    ret = posix_memalign((void **)&buffer, BSIZE, (buffer_capacity * block_size));
                    if ( ret < 0 ){
                        log_mesg(0, 1, 1, debug, _("%s, %i, memory for read posix_memalign error\n"), __func__, __LINE__);
                    }
                    memset(buffer, 0, (buffer_capacity * block_size));
                } else {
                    buffer = (char*)malloc(buffer_capacity * block_size);
                }

		if (buffer == NULL) {
			log_mesg(0, 1, 1, debug, _("%s, %i, not enough memory\n"), __func__, __LINE__);
		}
		ptc_runtime_track_mem(buffer);

		if (target_stdout) {
			empty_buffer = malloc(block_size);
			if (empty_buffer == NULL) {
				log_mesg(0, 1, 1, debug, _("%s, %i, not enough memory\n"), __func__, __LINE__);
				return -1;
			}
			memset(empty_buffer, 0, block_size);
			ptc_runtime_track_mem(empty_buffer);
		}

		block_id = 0;

		if (lseek(dfr, 0, SEEK_SET) == (off_t)-1)
			log_mesg(0, 1, 1, debug, _("source seek ERROR:%d\n"), strerror(errno));
		if (skip_bytes(&dfw, empty_buffer, block_size, opt.offset, &opt) != opt.offset) {
			log_mesg(0, 1, 1, debug, _("target seek ERROR:%s\n"), strerror(errno));
		}

		log_mesg(0, 0, 0, debug, "Total block %llu\n", blocks_total);

		/// start clone partition to partition
		log_mesg(1, 0, 0, debug, "start backup data device-to-device...\n");
		do {
			/// scan bitmap
			unsigned long long blocks_skip, blocks_read, read_size, write_size;
			off_t offset;

			if (engine_poll_cancel())
				break;

			/// skip unused blocks
			for (blocks_skip = 0;
			     block_id + blocks_skip < blocks_total &&
			     !pc_test_bit(block_id + blocks_skip, bitmap, fs_info.totalblock);
			     blocks_skip++);

			if (block_id + blocks_skip == blocks_total)
				break;

			if (blocks_skip) {
				if (skip_blocks(&dfw, empty_buffer, block_size, blocks_skip, &opt, &block_id) < 0) {
					log_mesg(0, 1, 1, debug, _("target seek ERROR:%s\n"), strerror(errno));
				}
			}

			/// read chunk from source
			for (blocks_read = 0;
			     block_id + blocks_read < blocks_total && blocks_read < buffer_capacity &&
			     pc_test_bit(block_id + blocks_read, bitmap, fs_info.totalblock);
			     ++blocks_read);

			if (!blocks_read)
				break;

			offset = (off_t)(block_id * block_size);
			if (lseek(dfr, offset, SEEK_SET) == (off_t)-1)
				log_mesg(0, 1, 1, debug, _("source seek ERROR:%s\n"), strerror(errno));

			/* The last block may be only partially present on the
			 * source device (e.g. the NTFS Boot Record copy after
			 * the end of the volume); never read past the source
			 * device boundary and zero-fill the padded remainder. */
			read_size = blocks_read * block_size;
			if (fs_info.device_size > (unsigned long long)offset &&
			    fs_info.device_size < (block_id + blocks_read) * block_size) {
				read_size = fs_info.device_size - offset;
				memset(buffer + read_size, 0, (blocks_read * block_size) - read_size);
			}

			r_size = read_all(&dfr, buffer, read_size, &opt);
			if (r_size != (int)read_size) {
				if ((r_size == -1) && (errno == EIO)) {
					if (opt.rescue) {
						memset(buffer, 0, blocks_read * block_size);
						for (r_size = 0; r_size < blocks_read * block_size; r_size += PART_SECTOR_SIZE)
							rescue_sector(&dfr, offset + r_size, buffer + r_size, &opt);
					} else
						log_mesg(0, 1, 1, debug, "%s", bad_sectors_warning_msg);
				} else
					log_mesg(0, 1, 1, debug, _("source read ERROR %s\n"), strerror(errno));
			} else if (read_size < blocks_read * block_size) {
				/* Account for the zero-filled padding so the
				 * r_size/w_size check below compares whole blocks. */
				r_size = blocks_read * block_size;
			}

			/* Never write past the source device boundary; the padded
			 * remainder of the last block has no counterpart on the
			 * target device. */
			write_size = blocks_read * block_size;
			if (fs_info.device_size > (unsigned long long)offset &&
			    fs_info.device_size < (block_id + blocks_read) * block_size)
				write_size = fs_info.device_size - offset;

			/// write buffer to target
			w_size = write_all(&dfw, buffer, write_size, &opt);
			if (w_size != (int)write_size) {
				if (opt.skip_write_error)
					log_mesg(0, 0, 1, debug, _("skip write block %lli error:%s\n"), block_id, strerror(errno));
				else
					log_mesg(0, 1, 1, debug, _("write block %lli ERROR:%s\n"), block_id, strerror(errno));
			} else if (write_size < blocks_read * block_size) {
				/* Account for the padding not written past the
				 * device boundary (see the read side above). */
				w_size = blocks_read * block_size;
			}

			/// count copied block
			copied += blocks_read;

			/// next block
			block_id += blocks_read;

			/// read or write error
			if (r_size != w_size) {
				if (opt.skip_write_error)
					log_mesg(0, 0, 1, debug, _("read and write different\n"));
				else
					log_mesg(0, 1, 1, debug, _("read and write different\n"));
			}
		} while (1);

		ptc_runtime_untrack_mem(buffer);
		free(buffer);
		if (empty_buffer) {
		    if (engine_cancelled) {
			ptc_runtime_untrack_mem(empty_buffer);
			free(empty_buffer);
		    } else {
			if (block_id < blocks_total && skip_blocks(&dfw, empty_buffer, block_size, blocks_total - block_id, &opt, &block_id) < 0) {
				log_mesg(0, 0, 1, debug, _("write empty ERROR:%s\n"), strerror(errno));
			}
			if (block_id * block_size < fs_info.device_size && skip_bytes(&dfw, empty_buffer, block_size, fs_info.device_size - block_id * block_size, &opt) != fs_info.device_size - block_id * block_size) {
				log_mesg(0, 0, 1, debug, _("write empty ERROR:%s\n"), strerror(errno));
			}
			ptc_runtime_untrack_mem(empty_buffer);
			free(empty_buffer);
		    }
		}

		/// restore_raw_file option
		if (!engine_cancelled && opt.restore_raw_file && !pc_test_bit(blocks_total - 1, bitmap, fs_info.totalblock)) {
		    if (ftruncate(dfw, (off_t)fs_info.device_size) == -1){
			log_mesg(0, 0, 1, debug, _("ftruncate ERROR:%s\n"), strerror(errno));
		    }
		    log_mesg(1, 0, 0, debug, "ftruncate:%llu\n", (off_t)fs_info.device_size);
		}

	} else if (opt.domain) {

		int cmp, nx_current = 0;
		unsigned long long next_block_id = 0;
		log_mesg(0, 0, 0, debug, "Total block %i\n", fs_info.totalblock);
		log_mesg(1, 0, 0, debug, "start writing domain log...\n");
		// write domain log comment and status line
		dprintf(dfw, "# Domain logfile created by %s v%s\n", get_exec_name(), VERSION);
		dprintf(dfw, "# Source: %s\n", opt.source);
		dprintf(dfw, "# Offset: 0x%08llX\n", (unsigned long long)opt.offset_domain);
		dprintf(dfw, "# current_pos  current_status\n");
		dprintf(dfw, "0x%08llX     ?\n", opt.offset_domain + (fs_info.totalblock * fs_info.block_size));
		dprintf(dfw, "#      pos        size  status\n");
		// start logging the used/unused areas
		cmp = pc_test_bit(0, bitmap, fs_info.totalblock);
		for (block_id = 0; block_id <= fs_info.totalblock; block_id++) {
			if (engine_poll_cancel())
				break;
			if (block_id < fs_info.totalblock) {
				nx_current = pc_test_bit(block_id, bitmap, fs_info.totalblock);
				if (nx_current)
					copied++;
			} else
				nx_current = -1;
			if (nx_current != cmp) {
				dprintf(dfw, "0x%08llX  0x%08llX  %c\n",
					opt.offset_domain + (next_block_id * fs_info.block_size),
					(block_id - next_block_id) * fs_info.block_size,
					cmp ? '+' : '?');
				next_block_id = block_id;
				cmp = nx_current;
			}
			// don't bother updating progress
		} /// end of for
	} else if (opt.ddd) {

		char *buffer = NULL;
		int block_size = fs_info.block_size;
		unsigned long long blocks_total = fs_info.totalblock;
		int blocks_in_buffer = block_size < opt.buffer_size ? opt.buffer_size / block_size : 1;

		// SHA1 for torrent info
		bt_info_t bt;
                if ((opt.read_direct_io == 1) || (opt.write_direct_io == 1)){
                    ret = posix_memalign((void **)&buffer, BSIZE, (blocks_in_buffer * block_size));
                    if ( ret < 0 ){
                        log_mesg(0, 1, 1, debug, _("%s, %i, memory for read posix_memalign error\n"), __func__, __LINE__);
                    }
                    memset(buffer, 0, (blocks_in_buffer * block_size));
                } else {
                    buffer = (char*)malloc(blocks_in_buffer * block_size);
                }

		if (buffer == NULL) {
			log_mesg(0, 1, 1, debug, _("%s, %i, not enough memory\n"), __func__, __LINE__);
		}
		ptc_runtime_track_mem(buffer);

		block_id = 0;

		// init SHA1 for torrent info
		if (opt.blockfile == 1) {
			init_bt_info(&bt, target, block_size, blocks_total);
		}

		log_mesg(0, 0, 0, debug, "Total block %llu\n", blocks_total);

		/// start clone partition to partition
		log_mesg(1, 0, 0, debug, "start backup data device-to-device...\n");
		do {
			/// scan bitmap
			unsigned long long blocks_read, read_size, write_size;

			if (engine_poll_cancel())
				break;

			/// read chunk from source
			for (blocks_read = 0;
			     block_id + blocks_read < blocks_total && blocks_read < blocks_in_buffer &&
			     pc_test_bit(block_id + blocks_read, bitmap, fs_info.totalblock);
			     blocks_read++);

			if (!blocks_read)
				break;

			/* The last block may be only partially present on the
			 * source device (e.g. the NTFS Boot Record copy after
			 * the end of the volume); never read past the source
			 * device boundary and zero-fill the padded remainder. */
			read_size = blocks_read * block_size;
			if (fs_info.device_size > block_id * (unsigned long long)block_size &&
			    fs_info.device_size < (block_id + blocks_read) * block_size) {
				read_size = fs_info.device_size - block_id * (unsigned long long)block_size;
				memset(buffer + read_size, 0, (blocks_read * block_size) - read_size);
			}

			r_size = read_all(&dfr, buffer, read_size, &opt);
			if (r_size != (int)read_size) {
				if ((r_size == -1) && (errno == EIO)) {
					if (opt.rescue) {
                        assert(buffer != NULL);
						memset(buffer, 0, blocks_read * block_size);
						for (r_size = 0; r_size < blocks_read * block_size; r_size += PART_SECTOR_SIZE)
							rescue_sector(&dfr, block_id * (unsigned long long)block_size + r_size, buffer + r_size, &opt);
					} else
						log_mesg(0, 1, 1, debug, "%s", bad_sectors_warning_msg);
				} else if (r_size == 0){ // done for ddd
				    /// write buffer to target
                                                                        if (opt.blockfile == 1){
                                    					update_bt_info(&bt,
                                    						       copied * block_size,
                                    						       buffer, rescue_write_size);
                                    
                                    					if (opt.torrent_only == 1) {
                                    						w_size = rescue_write_size;
                                    					} else {
                                                                            w_size = write_block_file(target, buffer, rescue_write_size, copied*block_size, &opt);
                                    					}
                                                                        } else {                                        w_size = write_all(&dfw, buffer, rescue_write_size, &opt);
                                    }
				    break;
				} else
					log_mesg(0, 1, 1, debug, _("source read ERROR %s\n"), strerror(errno));
			} else if (read_size < blocks_read * block_size) {
				/* Account for the zero-filled padding so the
				 * r_size/w_size check below compares whole blocks. */
				r_size = blocks_read * block_size;
			}

			/* Never write past the source device boundary; the padded
			 * remainder of the last block has no counterpart on the
			 * target device. */
			write_size = blocks_read * block_size;
			if (fs_info.device_size > block_id * (unsigned long long)block_size &&
			    fs_info.device_size < (block_id + blocks_read) * block_size)
				write_size = fs_info.device_size - block_id * (unsigned long long)block_size;

			/// write buffer to target
			if (opt.blockfile == 1){
				update_bt_info(&bt, copied * block_size, buffer,
					       blocks_read * block_size);

			    if (opt.torrent_only == 1) {
				    w_size = blocks_read * block_size;
			    } else {
			 	w_size = write_block_file(target, buffer, blocks_read * block_size, copied*block_size, &opt);
			    }
			} else {
			    w_size = write_all(&dfw, buffer, write_size, &opt);
			}
			if (w_size != (int)((opt.blockfile == 1) ? blocks_read * block_size : write_size)) {
				if (opt.skip_write_error)
					log_mesg(0, 0, 1, debug, _("skip write block %lli error:%s\n"), block_id, strerror(errno));
				else
					log_mesg(0, 1, 1, debug, _("write block %lli ERROR:%s\n"), block_id, strerror(errno));
			} else if ((opt.blockfile == 0) && write_size < blocks_read * block_size) {
				/* Account for the padding not written past the
				 * device boundary (see the read side above). */
				w_size = blocks_read * block_size;
			}

			/// count copied block
			copied += blocks_read;

			/// next block
			block_id += blocks_read;

			/// read or write error
			if (r_size != w_size) {
				if (opt.skip_write_error)
					log_mesg(0, 0, 1, debug, _("read and write different\n"));
				else
					log_mesg(0, 1, 1, debug, _("read and write different\n"));
			}
		} while (1);

		// finish SHA1 for torrent info
		if (opt.blockfile == 1 && !engine_cancelled) {
			torrent_final(&bt.torrent);
		}

		ptc_runtime_untrack_mem(buffer);
		free(buffer);

		/// restore_raw_file option
		if (!engine_cancelled && opt.restore_raw_file && !pc_test_bit(blocks_total - 1, bitmap, fs_info.totalblock)) {
		    if (ftruncate(dfw, (off_t)fs_info.device_size) == -1){
			log_mesg(0, 0, 1, debug, _("ftruncate ERROR:%s\n"), strerror(errno));
		    }
		    log_mesg(1, 0, 0, debug, "ftruncate:%llu\n", (off_t)fs_info.device_size);
		}



	}

	done = 1;
	pres = pthread_join(prog_thread, &p_result);
	ptc_runtime_untrack_thread(prog_thread);
	ptc_runtime_check_pending();
	if(pres)
	    log_mesg(0, 1, 1, debug, _("%s, %i, thread join error\n"), __func__, __LINE__);
	update_pui(&prog, copied, block_id, done);
	json_status_finish(&prog, copied, block_id);
	if (!opt.chkimg && !engine_cancelled)
		sync_data(dfw, &opt);
	if (!engine_cancelled)
		print_finish_info(opt);

	if (!opt.chkimg && !engine_cancelled) {
		/// Filesystem-specific post-clone fixups (e.g. HFS+ alternate volume
		/// header must be copied to the end of a larger target device).
		/// Only meaningful when writing to a block device (dd / restore / ddd);
		/// the default no-op returns 0 for image-file targets and clone mode.
		if (dfw != -1) {
			const ptc_fs_backend *fixup =
				ptc_fs_backend_by_magic(fs_info.fs);
			if (fixup != NULL && fixup->post_clone_fixup != NULL) {
				if (fixup->post_clone_fixup(&dfw, fs_info, opt) != 0)
					log_mesg(0, 0, 1, debug, _("%s: post_clone_fixup reported a non-fatal error\n"), __func__);
			}
			/// Make sure the fixup bytes are durable before close.
			sync_data(dfw, &opt);
		}
	}

	/// close source
	ptc_runtime_untrack_fd(dfr);
	close(dfr);
	/// close target
	if (dfw != -1) {
		ptc_runtime_untrack_fd(dfw);
		close_target(dfw);
	}
	/// free bitmp
	ptc_runtime_untrack_mem(bitmap);
	free(bitmap);
	ptc_runtime_remove_cleanup(ptc_pui_close_hook, (void *)(intptr_t)pui);
	close_pui(pui);
	if (engine_cancelled)
		log_mesg(0, 0, 1, debug, _("Operation cancelled.\n"));
	else if (!ptc_runtime_is_captured()) {
		if (!opt.chkimg)
			fprintf(stderr, _("Cloned successfully.\n"));
		else
			printf(_("Checked successfully.\n"));
	}
        now = time(&now);
        ptm = gmtime(&now);
        log_mesg(1, 0, 0, debug, "Partclone log finish at UTC %s", asctime(ptm));
	close_log();
#ifdef MEMTRACE
	muntrace();
#endif
	release_checksum();
	return engine_cancelled ? -2 : 0;      /// finish
}

void *thread_update_pui(void *arg) {
	int fresh = opt.fresh > 0 ? (int)opt.fresh : 1;

	(void)arg;
	while (!done) {
		if (!opt.quiet)
			update_pui(&prog, copied, block_id, done);
		json_status_update(&prog, copied, block_id, JSON_STATE_RUNNING);
		if (engine_progress_cb != NULL)
			engine_progress_cb(copied, prog.total, engine_progress_data);
		ptc_runtime_wait_stop(&done, fresh);
	}
	return NULL;
}

int ptc_engine_run_named(const char *backend_name, ptc_progress_func progress,
                         ptc_cancel_func cancelled, void *user_data) {
	const ptc_fs_backend *backend = NULL;

	if (backend_name != NULL) {
		backend = ptc_fs_backend_lookup(backend_name);
		if (backend == NULL)
			log_mesg(0, 1, 1, opt.debug,
			         _("Unknown filesystem backend: %s\n"), backend_name);
	}
	return ptc_engine_run(backend, progress, cancelled, user_data);
}

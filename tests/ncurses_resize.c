/*
 * ncurses_resize.c - pty harness for the ncurses terminal resize test
 * (GitHub issue #199).
 *
 * Usage: ncurses_resize <partclone.dd> <source> <fifo> <logfile>
 *
 * Runs partclone.dd with the ncurses UI on a pseudo terminal whose
 * output is throttled through <fifo>, so the clone keeps running for
 * the whole test on any machine.  The terminal is then resized and the
 * pty output is verified after each step:
 *
 *   1. 100x30: wait for the progress UI ("Data Block Process")
 *   2. 100x25: wait for a full repaint at the smaller valid size
 *   3. 100x12: wait for the "Terminal size too small" hint
 *   4. 100x30: wait for the progress UI again (issue #199 scenario)
 *              and for the replayed log history ("Starting to clone")
 *
 * Returns 0 when every phase is seen, 1 otherwise.
 */

#define _XOPEN_SOURCE 600

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define SCREEN_CAP (4 * 1024 * 1024)
#define DEADLINE_SECONDS 60

/* fifo drain budget per poll cycle: keeps the clone alive for the
 * whole test on any machine without letting it finish.  poll() returns
 * immediately while the fifo is readable, so the drain must be paced
 * by time, not by the poll timeout. */
#define FIFO_DRAIN_MAX (256 * 1024)
#define FIFO_DRAIN_PAUSE_US 40000

static int master_fd = -1;
static int fifo_fd = -1;
static pid_t child_pid = -1;

static char screen[SCREEN_CAP + 1];
static size_t screen_len = 0;

static void kill_child(void)
{
    if (child_pid > 0) {
        kill(child_pid, SIGKILL);
        waitpid(child_pid, NULL, 0);
        child_pid = -1;
    }
}

static void fail(const char *msg)
{
    size_t tail;
    size_t i;
    size_t start;

    fprintf(stderr, "FAIL: %s\n", msg);
    fprintf(stderr, "--- last 2KB of captured screen output ---\n");
    tail = screen_len > 2048 ? screen_len - 2048 : 0;
    start = tail;
    for (i = tail; i < screen_len; i++) {
        unsigned char c = (unsigned char)screen[i];
        if (c == '\n' || (c >= 32 && c < 127))
            continue;
        if (start < i)
            fwrite(screen + start, 1, i - start, stderr);
        fprintf(stderr, "\\x%02x", c);
        start = i + 1;
    }
    if (start < screen_len)
        fwrite(screen + start, 1, screen_len - start, stderr);
    fprintf(stderr, "\n--- end of screen output ---\n");
    kill_child();
    exit(1);
}

static void resize_pty(int rows, int cols)
{
    struct winsize ws;

    memset(&ws, 0, sizeof(ws));
    ws.ws_row = (unsigned short)rows;
    ws.ws_col = (unsigned short)cols;
    if (ioctl(master_fd, TIOCSWINSZ, &ws) != 0)
        fail("TIOCSWINSZ failed");
}

static const char *find_from(const char *needle, size_t from)
{
    if (from >= screen_len)
        return NULL;
    return strstr(screen + from, needle);
}

static void drain_master(void)
{
    char buf[65536];
    ssize_t n;

    for (;;) {
        n = read(master_fd, buf, sizeof(buf));
        if (n > 0) {
            if (screen_len + (size_t)n > SCREEN_CAP)
                fail("screen output buffer overflow");
            memcpy(screen + screen_len, buf, (size_t)n);
            screen_len += (size_t)n;
            screen[screen_len] = '\0';
            continue;
        }
        if (n == 0 || errno == EAGAIN || errno == EWOULDBLOCK)
            return;
        if (errno == EIO)
            /* all slave fds are closed: treat as EOF */
            return;
        if (errno == EINTR)
            continue;
        fail("read master failed");
    }
}

static void drain_fifo(void)
{
    char buf[FIFO_DRAIN_MAX];
    ssize_t n;

    n = read(fifo_fd, buf, sizeof(buf));
    if (n > 0)
        usleep(FIFO_DRAIN_PAUSE_US);
}

static void spawn_child(const char *bin, const char *src, const char *fifo,
                        const char *slave_path, const char *logfile)
{
    char *args[14];

    child_pid = fork();
    if (child_pid < 0)
        fail("fork failed");
    if (child_pid > 0)
        return;

    if (setsid() < 0)
        _exit(127);
    int slave_fd = open(slave_path, O_RDWR);
    if (slave_fd < 0)
        _exit(127);
    if (ioctl(slave_fd, TIOCSCTTY, 0) < 0)
        _exit(127);
    if (dup2(slave_fd, 0) < 0 || dup2(slave_fd, 1) < 0 || dup2(slave_fd, 2) < 0)
        _exit(127);
    if (slave_fd > 2)
        close(slave_fd);
    close(master_fd);
    close(fifo_fd);

    setenv("TERM", "xterm", 1);
    unsetenv("LINES");
    unsetenv("COLUMNS");

    args[0] = (char *)bin;
    args[1] = (char *)"-N";
    args[2] = (char *)"-s";
    args[3] = (char *)src;
    args[4] = (char *)"-O";
    args[5] = (char *)fifo;
    args[6] = (char *)"-C";
    args[7] = (char *)"--UI-fresh";
    args[8] = (char *)"1";
    args[9] = (char *)"-L";
    args[10] = (char *)logfile;
    args[11] = NULL;
    execv(bin, args);
    _exit(127);
}

int main(int argc, char **argv)
{
    const char *bin;
    const char *src;
    const char *fifo;
    const char *logfile;
    char *slave_path;
    struct pollfd fds[2];
    time_t deadline;
    int phase = 0;
    size_t mark = 0;

    if (argc != 5) {
        fprintf(stderr, "Usage: %s <partclone.dd> <source> <fifo> <logfile>\n", argv[0]);
        return 2;
    }
    bin = argv[1];
    src = argv[2];
    fifo = argv[3];
    logfile = argv[4];

    master_fd = posix_openpt(O_RDWR | O_NOCTTY);
    if (master_fd < 0)
        fail("posix_openpt failed");
    if (grantpt(master_fd) != 0 || unlockpt(master_fd) != 0)
        fail("grantpt/unlockpt failed");
    slave_path = ptsname(master_fd);
    if (slave_path == NULL)
        fail("ptsname failed");
    if (fcntl(master_fd, F_SETFL, fcntl(master_fd, F_GETFL) | O_NONBLOCK) != 0)
        fail("fcntl O_NONBLOCK failed");

    resize_pty(30, 100);

    /* open the fifo before the child so its open() never blocks */
    fifo_fd = open(fifo, O_RDWR | O_NONBLOCK);
    if (fifo_fd < 0)
        fail("open fifo failed");

    spawn_child(bin, src, fifo, slave_path, logfile);

    fds[0].fd = master_fd;
    fds[0].events = POLLIN;
    fds[1].fd = fifo_fd;
    fds[1].events = POLLIN;

    deadline = time(NULL) + DEADLINE_SECONDS;

    for (;;) {
        int pr;

        if (time(NULL) > deadline)
            fail("timeout waiting for expected screen content");
        if (waitpid(child_pid, NULL, WNOHANG) == child_pid)
            fail("partclone exited before the test finished");

        pr = poll(fds, 2, 100);
        if (pr < 0 && errno != EINTR)
            fail("poll failed");

        if (fds[0].revents & (POLLIN | POLLHUP))
            drain_master();
        if (fds[1].revents & (POLLIN | POLLHUP))
            drain_fifo();

        switch (phase) {
        case 0:
            if (find_from("Data Block Process", mark)) {
                printf("phase 1/4: progress UI shown, shrink terminal to 100x25\n");
                fflush(stdout);
                mark = screen_len;
                phase = 1;
                resize_pty(25, 100);
            }
            break;
        case 1:
            if (find_from("Data Block Process", mark)) {
                printf("phase 2/4: UI repainted at smaller size, shrink terminal to 100x12\n");
                fflush(stdout);
                mark = screen_len;
                phase = 2;
                resize_pty(12, 100);
            }
            break;
        case 2:
            if (find_from("Terminal size too small", mark)) {
                printf("phase 3/4: too-small hint shown, restore terminal to 100x30\n");
                fflush(stdout);
                mark = screen_len;
                phase = 3;
                resize_pty(30, 100);
            }
            break;
        case 3:
            if (find_from("Data Block Process", mark) && find_from("Starting to clone", mark)) {
                printf("phase 4/4: progress UI and log history rebuilt after resize\n");
                fflush(stdout);
                kill_child();
                printf("PASS: ncurses progress UI rebuilt on terminal resize\n");
                return 0;
            }
            break;
        }
    }
}

/**
 * ptc-client-test.c - Phase 3 library behaviour tests
 *
 * Exercises the pure C public API from a single process:
 *   - default log file is disabled and terminal output is suppressed,
 *   - log callback levels and error callback routing,
 *   - a log file that cannot be opened fails cleanly with PTC_ERR_IO,
 *   - malformed and truncated format 0002 images are rejected without
 *     exiting or aborting the process,
 *   - another operation can run after a failure,
 *   - concurrent operations fail immediately with PTC_ERR_BUSY,
 *   - cancellation returns PTC_ERR_CANCELLED.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include "libpartclone.h"

static int failures;

static void
fail(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    fprintf(stderr, "FAIL: ");
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
    failures++;
}

static int
path_join(char *dst, size_t size, const char *dir, const char *name)
{
    int n = snprintf(dst, size, "%s/%s", dir, name);

    return n > 0 && (size_t)n < size ? 0 : -1;
}

static int
write_source(const char *path, size_t size)
{
    unsigned char block[4096];
    int fd;
    size_t left;
    off_t offset = 0;

    fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0)
        return -1;
    if (ftruncate(fd, (off_t)size) != 0) {
        close(fd);
        return -1;
    }
    memset(block, 0, sizeof(block));
    for (size_t i = 0; i < sizeof(block); i++)
        block[i] = (unsigned char)(i * 37u + 11u);
    left = size;
    while (left > 0) {
        size_t chunk = left < sizeof(block) ? left : sizeof(block);
        if (pwrite(fd, block, chunk, offset) != (ssize_t)chunk) {
            close(fd);
            return -1;
        }
        offset += (off_t)chunk;
        left -= chunk;
    }
    return close(fd);
}

static int
create_file(const char *path, size_t size, const void *data, size_t data_size)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);

    if (fd < 0)
        return -1;
    if (data != NULL && data_size > 0 &&
        write(fd, data, data_size) != (ssize_t)data_size) {
        close(fd);
        return -1;
    }
    if (ftruncate(fd, (off_t)size) != 0) {
        close(fd);
        return -1;
    }
    return close(fd);
}

static int
copy_prefix(const char *src, const char *dst, size_t prefix)
{
    char buf[8192];
    int in = -1, out = -1;
    size_t left = prefix;

    in = open(src, O_RDONLY);
    if (in < 0)
        goto fail;
    out = open(dst, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (out < 0)
        goto fail;
    while (left > 0) {
        size_t chunk = left < sizeof(buf) ? left : sizeof(buf);
        ssize_t n = read(in, buf, chunk);
        if (n <= 0)
            goto fail;
        if (write(out, buf, (size_t)n) != n)
            goto fail;
        left -= (size_t)n;
    }
    close(in);
    close(out);
    return 0;

fail:
    if (in >= 0)
        close(in);
    if (out >= 0)
        close(out);
    return -1;
}

static long long
file_size(const char *path)
{
    struct stat st;

    if (stat(path, &st) != 0)
        return -1;
    return (long long)st.st_size;
}

typedef struct {
    int saved_out;
    int saved_err;
    char path[PATH_MAX];
} TerminalCapture;

static int
terminal_capture_begin(TerminalCapture *cap, const char *path)
{
    int fd;

    fflush(NULL);
    snprintf(cap->path, sizeof(cap->path), "%s", path);
    cap->saved_out = dup(STDOUT_FILENO);
    cap->saved_err = dup(STDERR_FILENO);
    if (cap->saved_out < 0 || cap->saved_err < 0)
        return -1;
    fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0)
        return -1;
    if (dup2(fd, STDOUT_FILENO) < 0 || dup2(fd, STDERR_FILENO) < 0) {
        close(fd);
        return -1;
    }
    close(fd);
    return 0;
}

static long long
terminal_capture_end(TerminalCapture *cap)
{
    long long size;

    fflush(NULL);
    dup2(cap->saved_out, STDOUT_FILENO);
    dup2(cap->saved_err, STDERR_FILENO);
    close(cap->saved_out);
    close(cap->saved_err);
    size = file_size(cap->path);
    return size;
}

typedef struct {
    int debug;
    int info;
    int warning;
    int error;
    int total;
    char first_error[256];
} LogRecord;

static void
record_log(PtcLogLevel level, const char *message, void *user_data)
{
    LogRecord *rec = user_data;

    rec->total++;
    switch (level) {
    case PTC_LOG_DEBUG:   rec->debug++; break;
    case PTC_LOG_INFO:    rec->info++; break;
    case PTC_LOG_WARNING: rec->warning++; break;
    case PTC_LOG_ERROR:
        rec->error++;
        if (rec->first_error[0] == '\0' && message != NULL)
            snprintf(rec->first_error, sizeof(rec->first_error), "%s",
                     message);
        break;
    }
}

static int
run_op(PtcMode mode, const char *backend, const char *source,
       const char *target, const char *logfile, PtcCallbacks *callbacks,
       PtcCancelFunc cancel, void *cancel_data, unsigned int debug,
       PtcError *error)
{
    PtcClient *client;
    int status;

    client = ptc_client_new();
    if (client == NULL) {
        fail("ptc_client_new failed");
        return PTC_ERR_NOMEM;
    }
    ptc_client_set_mode(client, mode);
    ptc_client_set_backend(client, backend);
    ptc_client_set_source(client, source);
    ptc_client_set_target(client, target);
    ptc_client_set_logfile(client, logfile);
    ptc_client_set_quiet(client, 1);
    ptc_client_set_check(client, 0);
    ptc_client_set_overwrite(client, 1);
    ptc_client_set_debug(client, debug);

    status = ptc_client_run(client, callbacks, cancel, cancel_data, error);
    ptc_client_free(client);
    return status;
}

static int
cancel_now(void *user_data)
{
    (void)user_data;
    return 1;
}

typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    int entered;
    int release;
} BlockCancel;

static int
blocking_cancel(void *user_data)
{
    BlockCancel *bc = user_data;

    pthread_mutex_lock(&bc->mu);
    bc->entered = 1;
    pthread_cond_broadcast(&bc->cv);
    while (!bc->release)
        pthread_cond_wait(&bc->cv, &bc->mu);
    pthread_mutex_unlock(&bc->mu);
    return 1;
}

typedef struct {
    PtcClient *client;
    BlockCancel *bc;
    int status;
    PtcError error;
} BusyThread;

static void *
busy_thread_main(void *data)
{
    BusyThread *t = data;

    t->status = ptc_client_run(t->client, NULL, blocking_cancel, t->bc,
                               &t->error);
    return NULL;
}

static void
test_logfile_and_suppression(const char *dir, const char *source,
                             const char *good_target)
{
    char badlog[PATH_MAX], oklog[PATH_MAX], term[PATH_MAX], img[PATH_MAX];
    PtcError error;
    PtcClient *client;
    TerminalCapture cap;
    int status;
    long long term_size;

    if (path_join(badlog, sizeof(badlog), dir, "missing/log.txt") != 0 ||
        path_join(oklog, sizeof(oklog), dir, "ok.log") != 0 ||
        path_join(term, sizeof(term), dir, "term1.txt") != 0 ||
        path_join(img, sizeof(img), dir, "fs2.ptc") != 0)
        return;

    client = ptc_client_new();
    if (client == NULL) {
        fail("ptc_client_new failed");
        return;
    }
    if (ptc_client_get_logfile(client) != NULL)
        fail("default logfile is not NULL");

    ptc_error_clear(&error);
    status = ptc_client_run(NULL, NULL, NULL, NULL, &error);
    if (status != PTC_ERR_INVALID_ARG || error.code != PTC_ERR_INVALID_ARG ||
        error.message[0] == '\0')
        fail("NULL client returned %d (error %d '%s')", status, error.code,
             error.message);

    ptc_client_set_mode(client, PTC_MODE_CLONE);
    ptc_client_set_backend(client, "raw");
    ptc_client_set_source(client, source);
    ptc_client_set_target(client, good_target);
    ptc_client_set_quiet(client, 1);
    ptc_client_set_check(client, 0);
    ptc_client_set_overwrite(client, 1);
    ptc_client_set_logfile(client, badlog);

    status = ptc_client_run(client, NULL, NULL, NULL, &error);
    if (status != PTC_ERR_IO || error.code != PTC_ERR_IO ||
        error.message[0] == '\0')
        fail("unopenable logfile returned %d (error %d '%s')", status,
             error.code, error.message);

    /* The same client must be reusable after the failed run.  Also check that
     * a successful library run writes nothing to stdout or stderr. */
    ptc_client_set_logfile(client, NULL);
    ptc_client_set_target(client, img);
    ptc_error_clear(&error);
    if (terminal_capture_begin(&cap, term) != 0) {
        fail("terminal capture setup failed");
        ptc_client_free(client);
        return;
    }
    status = ptc_client_run(client, NULL, NULL, NULL, &error);
    term_size = terminal_capture_end(&cap);
    if (status != PTC_OK || error.code != PTC_OK)
        fail("clone after failed run returned %d (error %d '%s')", status,
             error.code, error.message);
    if (term_size != 0)
        fail("library mode wrote %lld bytes to stdout/stderr", term_size);

    /* Explicit logfile still works and receives engine messages. */
    ptc_client_set_target(client, good_target);
    ptc_client_set_logfile(client, oklog);
    status = ptc_client_run(client, NULL, NULL, NULL, &error);
    if (status != PTC_OK)
        fail("clone with logfile returned %d ('%s')", status, error.message);
    if (file_size(oklog) <= 0)
        fail("explicit logfile was not written");
    ptc_client_set_logfile(client, NULL);
    if (ptc_client_get_logfile(client) != NULL)
        fail("clearing logfile did not reset it to NULL");
    ptc_client_free(client);
}

static void
test_log_callback_and_fatal(const char *dir, const char *source,
                            const char *good_target, const char *good_image)
{
    char garbage[PATH_MAX], out[PATH_MAX], term[PATH_MAX];
    PtcError error;
    PtcCallbacks callbacks = { 0 };
    LogRecord logs = { 0 };
    TerminalCapture cap;
    int status;
    long long term_size;

    if (path_join(garbage, sizeof(garbage), dir, "garbage.img") != 0 ||
        path_join(out, sizeof(out), dir, "garbage.out") != 0 ||
        path_join(term, sizeof(term), dir, "term2.txt") != 0)
        return;
    if (create_file(garbage, 128, "this is not a partclone image", 28) != 0 ||
        create_file(out, 2 * 1024 * 1024, NULL, 0) != 0) {
        fail("could not create garbage fixture");
        return;
    }

    callbacks.log = record_log;
    callbacks.user_data = &logs;
    status = run_op(PTC_MODE_CLONE, "raw", source, good_target, NULL,
                    &callbacks, NULL, NULL, 0, &error);
    if (status != PTC_OK)
        fail("clone for log callback returned %d ('%s')", status,
             error.message);
    if (logs.info <= 0)
        fail("log callback received no INFO messages");
    if (logs.error != 0)
        fail("successful clone produced %d ERROR log messages", logs.error);

    memset(&logs, 0, sizeof(logs));
    callbacks.user_data = &logs;
    if (terminal_capture_begin(&cap, term) != 0) {
        fail("terminal capture setup failed");
        return;
    }
    status = run_op(PTC_MODE_RESTORE, NULL, garbage, out, NULL,
                    &callbacks, NULL, NULL, 0, &error);
    term_size = terminal_capture_end(&cap);
    if (status != PTC_ERR_FORMAT || error.code != PTC_ERR_FORMAT ||
        error.message[0] == '\0')
        fail("garbage restore returned %d (error %d '%s')", status,
             error.code, error.message);
    if (logs.error <= 0 || logs.first_error[0] == '\0')
        fail("fatal error was not delivered to the log callback");
    if (term_size != 0)
        fail("failing library restore wrote %lld bytes to terminal",
             term_size);

    /* A valid check must work in the same process after the fatal errors. */
    status = run_op(PTC_MODE_CHKIMG, NULL, good_image, NULL, NULL, NULL,
                    NULL, NULL, 0, &error);
    if (status != PTC_OK)
        fail("valid check after failures returned %d ('%s')", status,
             error.message);
}

static void
test_truncated_images(const char *dir, const char *fs_image)
{
    static const size_t fs_prefixes[] = { 32, 100, 512 };
    char path[PATH_MAX], truncated[PATH_MAX];
    PtcError error;
    PtcImage *image;
    int status;
    long long size;

    if (path_join(path, sizeof(path), dir, "garbage2.img") != 0 ||
        create_file(path, 64, "not an image", 12) != 0) {
        fail("could not create image fixture");
        return;
    }

    image = ptc_image_new_from_file(path, &error);
    if (image != NULL || error.code != PTC_ERR_FORMAT ||
        error.message[0] == '\0') {
        fail("PtcImage on garbage returned %p status %d", (void *)image,
             error.code);
        ptc_image_free(image);
    }

    image = ptc_image_new_from_file("/definitely/not/here.img", &error);
    if (image != NULL || error.code != PTC_ERR_IO || error.message[0] == '\0') {
        fail("PtcImage on missing file returned %p status %d", (void *)image,
             error.code);
        ptc_image_free(image);
    }

    for (size_t i = 0; i < sizeof(fs_prefixes) / sizeof(fs_prefixes[0]); i++) {
        if (path_join(truncated, sizeof(truncated), dir, "trunc_fs.ptc") != 0 ||
            copy_prefix(fs_image, truncated, fs_prefixes[i]) != 0) {
            fail("could not create truncated 0002 fixture");
            continue;
        }
        if (fs_prefixes[i] < 256) {
            image = ptc_image_new_from_file(truncated, &error);
            if (image != NULL) {
                fail("PtcImage accepted a %zu-byte 0002 image",
                     fs_prefixes[i]);
                ptc_image_free(image);
            }
        }
        status = run_op(PTC_MODE_CHKIMG, NULL, truncated, NULL, NULL, NULL,
                        NULL, NULL, 0, &error);
        if (status == PTC_OK || error.code == PTC_OK ||
            error.message[0] == '\0')
            fail("truncated 0002 (%zu bytes) check returned %d ('%s')",
                 fs_prefixes[i], status, error.message);
    }

    /* A header-valid format 0002 image with a truncated bitmap/payload. */
    size = file_size(fs_image);
    if (size > 0) {
        size_t prefix = (size_t)size / 2;
        if (path_join(truncated, sizeof(truncated), dir, "trunc_fs_half.ptc") == 0 &&
            copy_prefix(fs_image, truncated, prefix) == 0) {
            status = run_op(PTC_MODE_CHKIMG, NULL, truncated, NULL, NULL, NULL,
                            NULL, NULL, 0, &error);
            if (status == PTC_OK || error.code == PTC_OK ||
                error.message[0] == '\0')
                fail("half-truncated 0002 check returned %d ('%s')", status,
                     error.message);
        }
    }

}

static void
test_busy_and_cancel(const char *dir, const char *source,
                     const char *fs_image)
{
    char img1[PATH_MAX], img2[PATH_MAX], cancel_fs[PATH_MAX];
    PtcError error, img_error;
    PtcClient *first = NULL, *second = NULL;
    BusyThread thread;
    BlockCancel bc;
    pthread_t tid;
    struct timespec timeout;
    PtcImage *image;
    int status, entered = 0;

    if (path_join(img1, sizeof(img1), dir, "busy1.ptc") != 0 ||
        path_join(img2, sizeof(img2), dir, "busy2.ptc") != 0 ||
        path_join(cancel_fs, sizeof(cancel_fs), dir, "cancel_fs.ptc") != 0)
        return;

    memset(&bc, 0, sizeof(bc));
    pthread_mutex_init(&bc.mu, NULL);
    pthread_cond_init(&bc.cv, NULL);
    memset(&thread, 0, sizeof(thread));

    first = ptc_client_new();
    if (first == NULL) {
        fail("ptc_client_new failed");
        goto out_cond;
    }
    ptc_client_set_mode(first, PTC_MODE_CLONE);
    ptc_client_set_backend(first, "raw");
    ptc_client_set_source(first, source);
    ptc_client_set_target(first, img1);
    ptc_client_set_quiet(first, 1);
    ptc_client_set_check(first, 0);
    ptc_client_set_overwrite(first, 1);

    thread.client = first;
    thread.bc = &bc;
    if (pthread_create(&tid, NULL, busy_thread_main, &thread) != 0) {
        fail("could not create busy test thread");
        goto out_cond;
    }

    clock_gettime(CLOCK_REALTIME, &timeout);
    timeout.tv_sec += 10;
    pthread_mutex_lock(&bc.mu);
    while (!bc.entered) {
        if (pthread_cond_timedwait(&bc.cv, &bc.mu, &timeout) == ETIMEDOUT)
            break;
    }
    entered = bc.entered;
    pthread_mutex_unlock(&bc.mu);
    if (!entered)
        fail("first operation did not reach the cancellation callback");

    if (entered) {
        second = ptc_client_new();
        if (second == NULL) {
            fail("ptc_client_new failed");
        } else {
            ptc_client_set_mode(second, PTC_MODE_CLONE);
            ptc_client_set_backend(second, "raw");
            ptc_client_set_source(second, source);
            ptc_client_set_target(second, img2);
            ptc_client_set_quiet(second, 1);
            ptc_client_set_check(second, 0);
            ptc_client_set_overwrite(second, 1);
            status = ptc_client_run(second, NULL, NULL, NULL, &error);
            if (status != PTC_ERR_BUSY || error.code != PTC_ERR_BUSY ||
                error.message[0] == '\0')
                fail("concurrent run returned %d (error %d '%s')", status,
                     error.code, error.message);
            ptc_client_free(second);
            second = NULL;
        }

        image = ptc_image_new_from_file(fs_image, &img_error);
        if (image != NULL || img_error.code != PTC_ERR_BUSY) {
            fail("PtcImage during a run returned %p status %d",
                 (void *)image, img_error.code);
            ptc_image_free(image);
        }
    }

    pthread_mutex_lock(&bc.mu);
    bc.release = 1;
    pthread_cond_broadcast(&bc.cv);
    pthread_mutex_unlock(&bc.mu);
    pthread_join(tid, NULL);
    ptc_client_free(first);
    first = NULL;

    if (entered &&
        (thread.status != PTC_ERR_CANCELLED ||
         thread.error.code != PTC_ERR_CANCELLED ||
         thread.error.message[0] == '\0'))
        fail("blocked operation returned %d (error %d '%s')",
             thread.status, thread.error.code, thread.error.message);

    status = run_op(PTC_MODE_CHKIMG, NULL, fs_image, NULL, NULL, NULL, NULL,
                    NULL, 0, &error);
    if (status != PTC_OK)
        fail("operation after busy/cancel returned %d ('%s')", status,
             error.message);

    status = run_op(PTC_MODE_CLONE, "raw", source, cancel_fs, NULL, NULL,
                    cancel_now, NULL, 0, &error);
    if (status != PTC_ERR_CANCELLED || error.code != PTC_ERR_CANCELLED ||
        error.message[0] == '\0')
        fail("immediate fs clone cancel returned %d (error %d '%s')",
             status, error.code, error.message);

out_cond:
    ptc_client_free(second);
    ptc_client_free(first);
    pthread_cond_destroy(&bc.cv);
    pthread_mutex_destroy(&bc.mu);
}

static void
remove_directory(const char *dir)
{
    DIR *d = opendir(dir);
    struct dirent *entry;

    if (d == NULL)
        return;
    while ((entry = readdir(d)) != NULL) {
        char path[PATH_MAX];

        if (strcmp(entry->d_name, ".") == 0 ||
            strcmp(entry->d_name, "..") == 0)
            continue;
        if (path_join(path, sizeof(path), dir, entry->d_name) == 0)
            unlink(path);
    }
    closedir(d);
    rmdir(dir);
}

int
main(void)
{
    char dir[] = "ptc-client-test-XXXXXX";
    char source[PATH_MAX], fs_image[PATH_MAX];
    char fs_image2[PATH_MAX], cb_image[PATH_MAX];
    PtcError error;
    PtcImage *image;
    int status;

    if (mkdtemp(dir) == NULL) {
        perror("mkdtemp");
        return 1;
    }
    if (path_join(source, sizeof(source), dir, "source.raw") != 0 ||
        path_join(fs_image, sizeof(fs_image), dir, "fs.ptc") != 0 ||
        path_join(fs_image2, sizeof(fs_image2), dir, "fs2-target.ptc") != 0 ||
        path_join(cb_image, sizeof(cb_image), dir, "cb.ptc") != 0) {
        remove_directory(dir);
        return 1;
    }
    if (write_source(source, 2 * 1024 * 1024) != 0) {
        perror("write_source");
        remove_directory(dir);
        return 1;
    }

    status = run_op(PTC_MODE_CLONE, "raw", source, fs_image, NULL, NULL, NULL,
                    NULL, 0, &error);
    if (status != PTC_OK) {
        fail("fixture fs clone returned %d ('%s')", status, error.message);
        goto done;
    }

    image = ptc_image_new_from_file(fs_image, &error);
    if (image == NULL ||
        strcmp(ptc_image_get_version(image), "0002") != 0 ||
        ptc_image_get_disk_size(image) != 2 * 1024 * 1024 ||
        ptc_image_get_filesystem(image) == NULL ||
        strcmp(ptc_image_get_filesystem(image), "raw") != 0)
        fail("valid image introspection failed ('%s')", error.message);
    ptc_image_free(image);

    test_logfile_and_suppression(dir, source, fs_image2);
    test_log_callback_and_fatal(dir, source, cb_image, fs_image);
    test_truncated_images(dir, fs_image);
    test_busy_and_cancel(dir, source, fs_image);

done:
    remove_directory(dir);
    if (failures != 0) {
        fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    printf("ptc-client-test: all checks passed\n");
    return 0;
}

/**
 * ptc-runtime.c - capture/unwind boundary and library-mode runtime
 *
 * Copyright (c) 2007~ Thomas Tsai <thomas at nchc org tw>
 *
 * This file is deliberately NOT compiled with the exit/abort redirection
 * header in effect (it cancels the macros below): when no capture boundary is
 * active it is the fallback implementation that calls libc directly.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include <config.h>

/* Cancel ptc-compat.h macros for this translation unit. */
#undef exit
#undef abort

#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include "ptc-runtime.h"

extern void close_log(void);
extern void release_checksum(void);
extern void json_status_reset(void);

/* Only one engine operation may run per process (enforced by PtcClient).
 * Keeping the current capture process-wide also lets the progress threads
 * suppress terminal output and report failures to the owner thread. */
static ptc_capture *ptc_capture_current;

/* The classic engine keeps its state in global variables, so one process may
 * run only one engine operation at a time. */
static pthread_mutex_t ptc_operation_lock = PTHREAD_MUTEX_INITIALIZER;

static int classify_log_message(const char *msg);

/* ------------------------------------------------------------------ */
/* Cleanup helpers                                                     */
/* ------------------------------------------------------------------ */

static void
capture_free_resources(ptc_capture *cap)
{
    /* Stop and join background progress threads first so that they can no
     * longer touch buffers, progress bars or backend state that is about to be
     * released. */
    while (cap->threads != NULL) {
        ptc_thread_node *node = cap->threads;
        cap->threads = node->next;
        if (node->stop_flag != NULL)
            __atomic_store_n((int *)(uintptr_t)node->stop_flag, 1, __ATOMIC_RELEASE);
        pthread_join(node->tid, NULL);
        free(node);
    }
    while (cap->cleanups != NULL) {
        ptc_cleanup_node *node = cap->cleanups;
        cap->cleanups = node->next;
        if (node->fn != NULL)
            node->fn(node->data);
        free(node);
    }
    while (cap->allocs != NULL) {
        ptc_mem_node *node = cap->allocs;
        cap->allocs = node->next;
        free(node->ptr);
        free(node);
    }
    while (cap->fds != NULL) {
        ptc_fd_node *node = cap->fds;
        cap->fds = node->next;
        close(node->fd);
        free(node);
    }
}

static void
set_capture_error(ptc_capture *cap, int status, const char *message)
{
    size_t len;

    if (status == PTC_OK)
        status = PTC_ERR_FAILED;
    cap->status = status;
    if (message == NULL)
        message = "Operation failed";
    snprintf(cap->message, sizeof(cap->message), "%s", message);
    len = strlen(cap->message);
    while (len > 0 && (cap->message[len - 1] == '\n' ||
                       cap->message[len - 1] == '\r'))
        cap->message[--len] = '\0';

    if (cap->error != NULL) {
        cap->error->code = status;
        snprintf(cap->error->message, sizeof(cap->error->message), "%s",
                 cap->message);
    }
}

void
ptc_runtime_capture_push(ptc_capture *cap, PtcError *error)
{
    if (cap == NULL)
        return;
    memset(cap, 0, sizeof(*cap));
    cap->prev = ptc_capture_current;
    cap->owner = pthread_self();
    cap->error = error;
    ptc_capture_current = cap;
    if (error != NULL) {
        error->code = PTC_OK;
        error->message[0] = '\0';
    }
}

void
ptc_runtime_capture_set_log(ptc_capture *cap, PtcLogFunc func, void *data)
{
    if (cap == NULL)
        return;
    cap->log_func = func;
    cap->log_data = data;
}

void
ptc_runtime_capture_pop(ptc_capture *cap)
{
    if (cap == NULL)
        return;
    if (cap->threads != NULL || cap->cleanups != NULL ||
        cap->allocs != NULL || cap->fds != NULL) {
        __atomic_store_n(&cap->unwinding, 1, __ATOMIC_RELEASE);
        capture_free_resources(cap);
    }
    if (ptc_capture_current == cap)
        ptc_capture_current = cap->prev;
    cap->prev = NULL;
    release_checksum();
    close_log();
    json_status_reset();
}

int
ptc_runtime_is_captured(void)
{
    return ptc_capture_current != NULL;
}

int
ptc_runtime_in_unwind(void)
{
    return ptc_capture_current != NULL &&
           __atomic_load_n(&ptc_capture_current->unwinding, __ATOMIC_ACQUIRE);
}

static void
strip_message(char *dst, size_t dst_size, const char *src)
{
    size_t len;

    if (dst == NULL || dst_size == 0)
        return;
    if (src == NULL)
        src = "";
    snprintf(dst, dst_size, "%s", src);
    len = strlen(dst);
    while (len > 0 && (dst[len - 1] == '\n' || dst[len - 1] == '\r' ||
                       dst[len - 1] == ' ' || dst[len - 1] == '\t'))
        dst[--len] = '\0';
}

void
ptc_runtime_emit_log(PtcLogLevel level, const char *message)
{
    ptc_capture *cap = ptc_capture_current;

    if (cap == NULL || message == NULL)
        return;
    if (__atomic_load_n(&cap->unwinding, __ATOMIC_ACQUIRE))
        return;

    /* Keep the most recent non-fatal message so that a generic fatal "Error
     * exit" can still be reported with the useful engine message that
     * preceded it, and so callers that get a non-zero return code can map it
     * to a status. */
    if (level != PTC_LOG_ERROR) {
        char clean[sizeof(cap->last_message)];
        strip_message(clean, sizeof(clean), message);
        if (clean[0] != '\0')
            snprintf(cap->last_message, sizeof(cap->last_message), "%s", clean);
    }

    if (cap->log_func != NULL)
        cap->log_func(level, message, cap->log_data);
}

const char *
ptc_runtime_last_message(void)
{
    ptc_capture *cap = ptc_capture_current;

    if (cap == NULL)
        return "";
    return cap->last_message;
}

int
ptc_runtime_last_status(void)
{
    ptc_capture *cap = ptc_capture_current;

    if (cap == NULL || cap->last_message[0] == '\0')
        return PTC_OK;
    return classify_log_message(cap->last_message);
}

int
ptc_runtime_trylock_operation(void)
{
    return pthread_mutex_trylock(&ptc_operation_lock) == 0;
}

void
ptc_runtime_unlock_operation(void)
{
    pthread_mutex_unlock(&ptc_operation_lock);
}

void
ptc_runtime_wait_stop(volatile void *stop, int seconds)
{
    int i, slices;

    if (seconds < 1)
        seconds = 1;
    slices = seconds * 10;
    for (i = 0; i < slices; i++) {
        if (stop != NULL && __atomic_load_n((int *)(uintptr_t)stop, __ATOMIC_ACQUIRE))
            break;
        usleep(100000);
    }
}

/* ------------------------------------------------------------------ */
/* Resource tracking                                                   */
/* ------------------------------------------------------------------ */

void
ptc_runtime_add_cleanup(void (*fn)(void *), void *data)
{
    ptc_capture *cap = ptc_capture_current;
    ptc_cleanup_node *node;

    if (cap == NULL || fn == NULL)
        return;
    node = malloc(sizeof(*node));
    if (node == NULL)
        return;
    node->fn = fn;
    node->data = data;
    node->next = cap->cleanups;
    cap->cleanups = node;
}

void
ptc_runtime_remove_cleanup(void (*fn)(void *), void *data)
{
    ptc_capture *cap = ptc_capture_current;
    ptc_cleanup_node **link;

    if (cap == NULL || fn == NULL)
        return;
    link = &cap->cleanups;
    while (*link != NULL) {
        ptc_cleanup_node *node = *link;
        if (node->fn == fn && node->data == data) {
            *link = node->next;
            free(node);
            return;
        }
        link = &node->next;
    }
}

void *
ptc_runtime_track_mem(void *ptr)
{
    ptc_capture *cap = ptc_capture_current;
    ptc_mem_node *node;

    if (cap == NULL || ptr == NULL)
        return ptr;
    for (node = cap->allocs; node != NULL; node = node->next) {
        if (node->ptr == ptr)
            return ptr;
    }
    node = malloc(sizeof(*node));
    if (node == NULL)
        return ptr;
    node->ptr = ptr;
    node->next = cap->allocs;
    cap->allocs = node;
    return ptr;
}

void
ptc_runtime_untrack_mem(void *ptr)
{
    ptc_capture *cap = ptc_capture_current;
    ptc_mem_node **link;

    if (cap == NULL || ptr == NULL)
        return;
    link = &cap->allocs;
    while (*link != NULL) {
        ptc_mem_node *node = *link;
        if (node->ptr == ptr) {
            *link = node->next;
            free(node);
            return;
        }
        link = &node->next;
    }
}

int
ptc_runtime_track_fd(int fd)
{
    ptc_capture *cap = ptc_capture_current;
    ptc_fd_node *node;

    /* Never take ownership of the process standard streams. */
    if (cap == NULL || fd <= 2)
        return fd;
    for (node = cap->fds; node != NULL; node = node->next) {
        if (node->fd == fd)
            return fd;
    }
    node = malloc(sizeof(*node));
    if (node == NULL)
        return fd;
    node->fd = fd;
    node->next = cap->fds;
    cap->fds = node;
    return fd;
}

void
ptc_runtime_untrack_fd(int fd)
{
    ptc_capture *cap = ptc_capture_current;
    ptc_fd_node **link;

    if (cap == NULL || fd <= 2)
        return;
    link = &cap->fds;
    while (*link != NULL) {
        ptc_fd_node *node = *link;
        if (node->fd == fd) {
            *link = node->next;
            free(node);
            return;
        }
        link = &node->next;
    }
}


void
ptc_runtime_track_thread(pthread_t tid, volatile void *stop_flag)
{
    ptc_capture *cap = ptc_capture_current;
    ptc_thread_node *node;

    if (cap == NULL)
        return;
    for (node = cap->threads; node != NULL; node = node->next) {
        if (pthread_equal(node->tid, tid))
            return;
    }
    node = malloc(sizeof(*node));
    if (node == NULL)
        return;
    node->tid = tid;
    node->stop_flag = stop_flag;
    node->next = cap->threads;
    cap->threads = node;
}

void
ptc_runtime_untrack_thread(pthread_t tid)
{
    ptc_capture *cap = ptc_capture_current;
    ptc_thread_node **link;

    if (cap == NULL)
        return;
    link = &cap->threads;
    while (*link != NULL) {
        ptc_thread_node *node = *link;
        if (pthread_equal(node->tid, tid)) {
            *link = node->next;
            free(node);
            return;
        }
        link = &node->next;
    }
}

/* ------------------------------------------------------------------ */
/* Failure and unwind                                                  */
/* ------------------------------------------------------------------ */

static int
contains_ci(const char *haystack, const char *needle)
{
    size_t nlen;

    if (haystack == NULL || needle == NULL)
        return 0;
    nlen = strlen(needle);
    if (nlen == 0)
        return 1;
    for (; *haystack != '\0'; haystack++) {
        if (strncasecmp(haystack, needle, nlen) == 0)
            return 1;
    }
    return 0;
}

static int
contains_cs(const char *haystack, const char *needle)
{
    return haystack != NULL && needle != NULL && strstr(haystack, needle) != NULL;
}

static int
classify_log_message(const char *msg)
{
    if (msg == NULL)
        return PTC_ERR_FAILED;

    if (contains_ci(msg, "not enough memory") ||
        contains_ci(msg, "out of memory") ||
        contains_ci(msg, "memory for") ||
        contains_ci(msg, "memory needed"))
        return PTC_ERR_NOMEM;

    if (contains_ci(msg, "not supported") ||
        contains_ci(msg, "unsupported") ||
        contains_ci(msg, "incompatible architecture"))
        return PTC_ERR_UNSUPPORTED;

    if (contains_ci(msg, "invalid image") ||
        contains_ci(msg, "not partclone image") ||
        contains_ci(msg, "not a partclone image") ||
        contains_ci(msg, "image_hdr") ||
        contains_ci(msg, "bitmagic") ||
        contains_ci(msg, "invalid header") ||
        contains_ci(msg, "header checksum") ||
        contains_ci(msg, "checksum error") ||
        contains_ci(msg, "corrupt") ||
        contains_ci(msg, "unable to read bitmap") ||
        contains_ci(msg, "read bitmap") ||
        contains_ci(msg, "bitmap's crc") ||
        contains_ci(msg, "source image too short") ||
        contains_cs(msg, "read ERROR") ||
        contains_ci(msg, "read magic") ||
        contains_ci(msg, "unknown bitmap mode") ||
        contains_ci(msg, "image version") ||
        contains_ci(msg, "blocks_per_checksum") ||
        contains_ci(msg, "block_size") ||
        contains_ci(msg, "usedblocks") ||
        contains_ci(msg, "totalblock") ||
        contains_ci(msg, "bad magic") ||
        contains_ci(msg, "invalid sector size") ||
        contains_ci(msg, "payload") ||
        contains_ci(msg, "too many") ||
        contains_ci(msg, "nothing to read"))
        return PTC_ERR_FORMAT;

    if (contains_ci(msg, "open logfile") ||
        contains_ci(msg, "open ") ||
        contains_ci(msg, "seek error") ||
        contains_ci(msg, "fstat") ||
        contains_ci(msg, "lseek") ||
        contains_ci(msg, "ftruncate") ||
        contains_ci(msg, "write block") ||
        contains_ci(msg, "write error") ||
        contains_ci(msg, "read error") ||
        contains_ci(msg, "image write error") ||
        contains_ci(msg, "cannot determine the size") ||
        contains_ci(msg, "unknown free space") ||
        contains_ci(msg, "free space") ||
        contains_ci(msg, "fsync error") ||
        contains_ci(msg, "i/o error") ||
        contains_ci(msg, "unable to open") ||
        contains_ci(msg, "cannot open"))
        return PTC_ERR_IO;

    return PTC_ERR_FAILED;
}

static int
message_is_generic(const char *msg)
{
    char clean[256];

    strip_message(clean, sizeof(clean), msg);
    return clean[0] == '\0' || strcasecmp(clean, "error exit") == 0 ||
           strcasecmp(clean, "partclone fail") == 0 ||
           strcasecmp(clean, "operation failed") == 0;
}

static void
runtime_unwind_owner(ptc_capture *cap, int status, const char *message)
    __attribute__((noreturn));

static void
runtime_unwind_owner(ptc_capture *cap, int status, const char *message)
{
    set_capture_error(cap, status, message);
    __atomic_store_n(&cap->unwinding, 1, __ATOMIC_RELEASE);

    capture_free_resources(cap);
    release_checksum();
    close_log();
    json_status_reset();

    longjmp(cap->env, 1);
}

static void
runtime_fail_common(int status, const char *message) __attribute__((noreturn));

static void
runtime_fail_common(int status, const char *message)
{
    ptc_capture *cap = ptc_capture_current;

    if (cap == NULL) {
        if (message != NULL)
            fprintf(stderr, "%s", message);
        exit(1);
    }

    if (!pthread_equal(pthread_self(), cap->owner)) {
        /* A progress/worker thread may not longjmp across threads.  Record
         * the failure and let the main loop notice it on its next checkpoint
         * (or simply terminate this worker cleanly if it never checks). */
        if (__atomic_load_n(&cap->failed, __ATOMIC_ACQUIRE) == 0 &&
            !__atomic_load_n(&cap->unwinding, __ATOMIC_ACQUIRE)) {
            set_capture_error(cap, status, message);
            __atomic_store_n(&cap->failed, 1, __ATOMIC_RELEASE);
        }
        pthread_exit(NULL);
    }

    /* On the owner thread. */
    runtime_unwind_owner(cap,
                         __atomic_load_n(&cap->failed, __ATOMIC_ACQUIRE) &&
                             cap->status != PTC_OK
                             ? cap->status : status,
                         __atomic_load_n(&cap->failed, __ATOMIC_ACQUIRE) &&
                                 cap->message[0] != '\0'
                             ? cap->message : message);
}

void
ptc_runtime_fail(int status, const char *fmt, ...)
{
    char message[512];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(message, sizeof(message), fmt, ap);
    va_end(ap);

    runtime_fail_common(status, message);
}

void
ptc_runtime_fail_from_log(const char *message)
{
    ptc_capture *cap = ptc_capture_current;
    const char *chosen = message;

    if (cap != NULL && message_is_generic(message) &&
        cap->last_message[0] != '\0')
        chosen = cap->last_message;

    runtime_fail_common(classify_log_message(chosen), chosen);
}

void
ptc_runtime_exit(int status)
{
    ptc_capture *cap = ptc_capture_current;

    if (cap == NULL)
        exit(status);

    ptc_runtime_fail(PTC_ERR_FAILED,
                     "Backend requested process exit(%d)", status);
}

void
ptc_runtime_abort(void)
{
    ptc_capture *cap = ptc_capture_current;

    if (cap == NULL)
        abort();

    ptc_runtime_fail(PTC_ERR_FAILED, "Backend called abort()");
}

void
ptc_runtime_check_pending(void)
{
    ptc_capture *cap = ptc_capture_current;

    if (cap == NULL ||
        !__atomic_load_n(&cap->failed, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&cap->unwinding, __ATOMIC_ACQUIRE))
        return;
    if (!pthread_equal(pthread_self(), cap->owner))
        return;
    runtime_unwind_owner(cap, cap->status, cap->message);
}

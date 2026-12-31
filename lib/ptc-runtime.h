/**
 * ptc-runtime.h - internal capture/unwind and library-mode runtime
 *
 * Copyright (c) 2007~ Thomas Tsai <thomas at nchc org tw>
 *
 * The classic clone engine reports fatal errors by writing a log message and
 * terminating the process.  Library callers must never see a fatal error tear
 * down their process, so every public operation runs inside a capture
 * boundary: fatal log messages and intercepted exit()/abort() calls record a
 * PtcError and longjmp back to the boundary after cleaning up the resources
 * registered for the operation.
 *
 * This header is internal to libpartclone.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#ifndef PTC_RUNTIME_H
#define PTC_RUNTIME_H

#include <pthread.h>
#include <setjmp.h>
#include <stddef.h>

#include "ptc-types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ptc_cleanup_node {
    void (*fn)(void *data);
    void *data;
    struct ptc_cleanup_node *next;
} ptc_cleanup_node;

typedef struct ptc_mem_node {
    void *ptr;
    struct ptc_mem_node *next;
} ptc_mem_node;

typedef struct ptc_fd_node {
    int fd;
    struct ptc_fd_node *next;
} ptc_fd_node;

typedef struct ptc_thread_node {
    pthread_t tid;
    volatile void *stop_flag;
    struct ptc_thread_node *next;
} ptc_thread_node;

/**
 * PtcCapture:
 *
 * State of one library operation's capture boundary.  The caller provides
 * the storage, calls ptc_runtime_capture_push() before setjmp(cap->env) and
 * ptc_runtime_capture_pop() on both the normal and the unwound path.
 */
typedef struct ptc_capture {
    jmp_buf env;
    struct ptc_capture *prev;
    pthread_t owner;
    int status;
    char message[256];
    char last_message[256];
    int unwinding;
    int failed;
    PtcError *error;
    PtcLogFunc log_func;
    void *log_data;
    ptc_cleanup_node *cleanups;
    ptc_thread_node *threads;
    ptc_mem_node *allocs;
    ptc_fd_node *fds;
} ptc_capture;

void ptc_runtime_capture_push(ptc_capture *cap, PtcError *error);
void ptc_runtime_capture_pop(ptc_capture *cap);
void ptc_runtime_capture_set_log(ptc_capture *cap, PtcLogFunc func, void *data);

/* Serialize operations that touch the engine's process-wide state. */
int  ptc_runtime_trylock_operation(void);
void ptc_runtime_unlock_operation(void);

/* Last non-fatal log message of the current capture, for error reporting when
 * an engine function returns a failure without going through a fatal log. */
const char *ptc_runtime_last_message(void);
int         ptc_runtime_last_status(void);

/* Sleep up to @seconds while polling *@stop every 100ms. */
void ptc_runtime_wait_stop(volatile void *stop, int seconds);

int ptc_runtime_is_captured(void);
int ptc_runtime_in_unwind(void);
void ptc_runtime_emit_log(PtcLogLevel level, const char *message);

void ptc_runtime_fail(int status, const char *fmt, ...)
    __attribute__((noreturn, format(printf, 2, 3)));
void ptc_runtime_fail_from_log(const char *message) __attribute__((noreturn));
void ptc_runtime_exit(int status) __attribute__((noreturn));
void ptc_runtime_abort(void) __attribute__((noreturn));
void ptc_runtime_check_pending(void);

void ptc_runtime_add_cleanup(void (*fn)(void *), void *data);
void ptc_runtime_remove_cleanup(void (*fn)(void *), void *data);

void ptc_runtime_track_thread(pthread_t tid, volatile void *stop_flag);
void ptc_runtime_untrack_thread(pthread_t tid);

void *ptc_runtime_track_mem(void *ptr);
void ptc_runtime_untrack_mem(void *ptr);
int ptc_runtime_track_fd(int fd);
void ptc_runtime_untrack_fd(int fd);

#ifdef __cplusplus
}
#endif

#endif /* PTC_RUNTIME_H */

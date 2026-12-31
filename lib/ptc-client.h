/**
 * ptc-client.h - part of libpartclone
 *
 * Copyright (c) 2007~ Thomas Tsai <thomas at nchc org tw>
 *
 * A pure C facade around the partclone engine.
 *
 * PtcClient drives a single clone, restore, check, device-to-device or domain
 * operation.  It is a thin facade over the classic command line engine and
 * reports progress through plain C callbacks.
 *
 * All calls are synchronous.  The core does not create threads: callers that
 * need asynchronous execution run ptc_client_run() in their own worker thread
 * and dispatch progress callbacks as appropriate for their toolkit.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#ifndef PTC_CLIENT_H
#define PTC_CLIENT_H

#include <stdint.h>

#include "ptc-types.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * PtcMode:
 * @PTC_MODE_CLONE: clone a filesystem into a partclone image.
 * @PTC_MODE_RESTORE: restore a partclone image onto a device.
 * @PTC_MODE_CHKIMG: verify a partclone image.
 * @PTC_MODE_DD: raw device-to-device copy.
 * @PTC_MODE_DOMAIN: create a ddrescue domain log from a source device.
 *
 * The operation performed by a PtcClient.
 */
typedef enum {
    PTC_MODE_CLONE = 0,
    PTC_MODE_RESTORE,
    PTC_MODE_CHKIMG,
    PTC_MODE_DD,
    PTC_MODE_DOMAIN
} PtcMode;

/**
 * PtcCallbacks:
 * @progress: (nullable): called periodically with the number of blocks copied
 *   and the total number of blocks.
 * @user_data: (closure): passed to every callback in this structure.
 * @log: (nullable): receives formatted engine log messages instead of stderr
 *   or a log file.
 *
 * Progress and log callbacks for an operation.  Callbacks are invoked while
 * ptc_client_run() is running, from the calling thread and/or from the
 * engine's internal progress thread, so they must be cheap and thread-safe
 * with respect to the caller's own state.  Strings passed to @log are only
 * valid for the duration of the callback.
 */
typedef struct {
    void (*progress)(uint64_t copied, uint64_t total, void *user_data);
    void *user_data;
    PtcLogFunc log;
} PtcCallbacks;

/**
 * PtcCancelFunc:
 * @user_data: (closure): caller supplied cancellation state.
 *
 * Cancellation callback polled by the engine between block strips.  When it
 * returns non-zero the operation is aborted as soon
 * as possible and ptc_client_run() returns %PTC_ERR_CANCELLED (the target is
 * left incomplete).  It may be called from the thread that runs the engine;
 * it must be cheap and must not block.
 *
 * Returns: non-zero when the caller wants to abort the operation.
 */
typedef int (*PtcCancelFunc)(void *user_data);

typedef struct PtcClient PtcClient;

/**
 * ptc_client_new:
 *
 * Creates a new client with default options (clone mode, CRC32 checksum, the
 * default buffer size, ...).
 *
 * Returns: (transfer full) (nullable): a new #PtcClient, or %NULL if memory
 * allocation failed.  Release it with ptc_client_free().
 */
PtcClient *ptc_client_new(void);

/**
 * ptc_client_free:
 * @self: (nullable): a #PtcClient.
 *
 * Releases a client created by ptc_client_new().
 */
void ptc_client_free(PtcClient *self);

void     ptc_client_set_mode(PtcClient *self, PtcMode mode);
PtcMode  ptc_client_get_mode(const PtcClient *self);

void     ptc_client_set_source(PtcClient *self, const char *source);
const char *ptc_client_get_source(const PtcClient *self);

void     ptc_client_set_target(PtcClient *self, const char *target);
const char *ptc_client_get_target(const PtcClient *self);

/**
 * ptc_client_set_backend:
 * @self: a #PtcClient.
 * @backend: (nullable): a backend name such as "extfs" or "btrfs".  When %NULL
 *   the backend is auto detected from @source (clone/dd/domain) or read from
 *   the image (restore/check).
 */
void     ptc_client_set_backend(PtcClient *self, const char *backend);
const char *ptc_client_get_backend(const PtcClient *self);

void     ptc_client_set_device_size(PtcClient *self, uint64_t device_size);
uint64_t ptc_client_get_device_size(const PtcClient *self);

void     ptc_client_set_debug(PtcClient *self, unsigned int debug);
unsigned int ptc_client_get_debug(const PtcClient *self);

/**
 * ptc_client_set_logfile:
 * @self: a #PtcClient.
 * @logfile: (nullable): file to receive log messages, or %NULL (the default)
 *   to disable the log file.
 *
 * Unlike the command line tools, a #PtcClient does not write to
 * ``/var/log/partclone.log`` unless a log file is explicitly set here.
 */
void     ptc_client_set_logfile(PtcClient *self, const char *logfile);
const char *ptc_client_get_logfile(const PtcClient *self);

void     ptc_client_set_quiet(PtcClient *self, int quiet);
int      ptc_client_get_quiet(const PtcClient *self);

void     ptc_client_set_overwrite(PtcClient *self, int overwrite);
int      ptc_client_get_overwrite(const PtcClient *self);

/**
 * ptc_client_set_check:
 * @self: a #PtcClient.
 * @check: 0 to disable the target size / free space checks (the ``-C``
 *   command line option), which also allows restoring onto a not yet existing
 *   regular file.
 */
void     ptc_client_set_check(PtcClient *self, int check);
int      ptc_client_get_check(const PtcClient *self);

/**
 * ptc_client_set_force:
 * @self: a #PtcClient.
 * @force: non-zero to ignore recoverable metadata errors (the ``-F`` option).
 */
void     ptc_client_set_force(PtcClient *self, int force);
int      ptc_client_get_force(const PtcClient *self);

/**
 * ptc_client_run:
 * @self: a #PtcClient.
 * @callbacks: (nullable): progress callbacks, or %NULL.
 * @cancelled: (nullable): cancellation callback, or %NULL.
 * @cancel_data: (closure): passed to @cancelled.
 * @error: (nullable): return location for an error report.
 *
 * Runs the operation synchronously.
 *
 * Because the underlying engine keeps its state in global variables a single
 * process can only run one operation at a time.  A second concurrent call
 * fails immediately with %PTC_ERR_BUSY instead of blocking.
 *
 * Terminal progress output, stderr messages and the default log file
 * (``/var/log/partclone.log``) are suppressed in library mode.  Progress is
 * reported through @callbacks and log messages through @callbacks->log; if a
 * log file was set with ptc_client_set_logfile() it is still written.
 *
 * Fatal engine errors are caught at the API boundary: ptc_client_run() never
 * exits or aborts the process and always releases its resources, so another
 * operation may be started after a failure.
 *
 * Cancelling through @cancelled aborts the operation at the next block
 * boundary in every mode.  The call then returns
 * %PTC_ERR_CANCELLED and the target (image or device) is left incomplete.
 *
 * Returns: %PTC_OK on success, or a negative @PtcStatus value on error.  When
 * an error occurs and @error is not %NULL it is filled in with the status code
 * and a human readable message.
 */
int ptc_client_run(PtcClient *self,
                   const PtcCallbacks *callbacks,
                   PtcCancelFunc cancelled,
                   void *cancel_data,
                   PtcError *error);

#ifdef __cplusplus
}
#endif

#endif /* PTC_CLIENT_H */

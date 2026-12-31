/**
 * ptc-types.h - common status and error types of libpartclone
 *
 * Copyright (c) 2007~ Thomas Tsai <thomas at nchc org tw>
 *
 * Pure C types shared by the public libpartclone headers.  No GLib, GObject
 * or GIO types are used anywhere in the public API.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#ifndef PTC_TYPES_H
#define PTC_TYPES_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * PtcStatus:
 * @PTC_OK: the operation succeeded.
 * @PTC_ERR_FAILED: generic engine failure.
 * @PTC_ERR_IO: an I/O or system call failed.
 * @PTC_ERR_CANCELLED: the caller's cancellation callback aborted the operation.
 * @PTC_ERR_INVALID_ARG: an invalid argument or mode was supplied.
 * @PTC_ERR_NOMEM: memory allocation failed.
 * @PTC_ERR_UNKNOWN_BACKEND: the requested filesystem backend does not exist.
 * @PTC_ERR_NO_BACKEND: no filesystem backend could be detected.
 * @PTC_ERR_FORMAT: the image is malformed or truncated.
 * @PTC_ERR_UNSUPPORTED: the image version or feature is not supported.
 * @PTC_ERR_BUSY: another operation is already running.
 *
 * Status codes returned by the libpartclone API.  Successful calls return
 * %PTC_OK (0); failures return a negative @PtcStatus value.
 */
typedef enum {
    PTC_OK                   = 0,
    PTC_ERR_FAILED           = -1,
    PTC_ERR_IO               = -2,
    PTC_ERR_CANCELLED        = -3,
    PTC_ERR_INVALID_ARG      = -4,
    PTC_ERR_NOMEM            = -5,
    PTC_ERR_UNKNOWN_BACKEND  = -6,
    PTC_ERR_NO_BACKEND       = -7,
    PTC_ERR_FORMAT           = -8,
    PTC_ERR_UNSUPPORTED      = -9,
    PTC_ERR_BUSY             = -10
} PtcStatus;

/**
 * PtcError:
 * @code: a @PtcStatus value.
 * @message: human readable error message, always NUL terminated.
 *
 * A plain C error report.  The caller owns the structure; no allocation or
 * explicit free is needed.  All functions that take a @PtcError pointer
 * clear it on entry and leave it with @code == %PTC_OK and an empty message
 * on success.
 */
typedef struct {
    int  code;
    char message[256];
} PtcError;

/**
 * PtcLogLevel:
 * @PTC_LOG_DEBUG: internal engine debug output.
 * @PTC_LOG_INFO: informational engine output.
 * @PTC_LOG_WARNING: a recoverable warning.
 * @PTC_LOG_ERROR: a fatal error that aborts the operation.
 *
 * Severity passed to a PtcCallbacks log callback.
 */
typedef enum {
    PTC_LOG_DEBUG   = 0,
    PTC_LOG_INFO    = 1,
    PTC_LOG_WARNING = 2,
    PTC_LOG_ERROR   = 3
} PtcLogLevel;

/**
 * PtcLogFunc:
 * @level: severity of the message.
 * @message: NUL terminated formatted message (valid only during the call).
 * @user_data: the closure passed in PtcCallbacks.
 *
 * Callback receiving the engine's log messages instead of writing them to
 * stderr or a log file.
 */
typedef void (*PtcLogFunc)(PtcLogLevel level, const char *message,
                           void *user_data);

/**
 * ptc_error_clear:
 * @error: (nullable): error structure to reset.
 *
 * Resets @error to %PTC_OK with an empty message.
 */
void ptc_error_clear(PtcError *error);

/**
 * ptc_status_name:
 * @status: a @PtcStatus value.
 *
 * Returns: a short static name for @status, never %NULL.
 */
const char *ptc_status_name(int status);

#ifdef __cplusplus
}
#endif

#endif /* PTC_TYPES_H */

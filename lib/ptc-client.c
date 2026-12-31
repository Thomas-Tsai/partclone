/**
 * ptc-client.c - part of libpartclone
 *
 * Copyright (c) 2007~ Thomas Tsai <thomas at nchc org tw>
 *
 * A high level pure C facade around the partclone engine.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include <config.h>

#include <pthread.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ptc-client.h"
#include "ptc-runtime.h"
#include "ptc-util.h"
#include "engine.h"
#include "checksum.h"

struct PtcClient {
    PtcMode mode;
    char *source;
    char *target;
    char *backend;
    char *logfile;
    uint64_t device_size;
    unsigned int debug;
    int quiet;
    int overwrite;
    int check;
    int force;
};

/* ------------------------------------------------------------------ */
/* Errors                                                              */
/* ------------------------------------------------------------------ */

static void
ptc_client_set_error(PtcError *error, int code, const char *fmt, ...)
{
    va_list ap;

    if (error == NULL)
        return;
    error->code = code;
    va_start(ap, fmt);
    vsnprintf(error->message, sizeof(error->message), fmt, ap);
    va_end(ap);
}

static void
replace_string(char **dst, const char *value)
{
    char *copy;

    if (value == NULL) {
        free(*dst);
        *dst = NULL;
        return;
    }
    copy = ptc_strdup(value);
    if (copy == NULL)
        return;
    free(*dst);
    *dst = copy;
}

/* ------------------------------------------------------------------ */
/* Construction and destruction                                        */
/* ------------------------------------------------------------------ */

PtcClient *
ptc_client_new(void)
{
    PtcClient *self = calloc(1, sizeof(*self));

    if (self == NULL)
        return NULL;

    self->mode = PTC_MODE_CLONE;
    self->device_size = 0;
    self->debug = 0;
    self->quiet = 0;
    self->overwrite = 0;
    self->check = 1;
    self->force = 0;
    self->logfile = NULL;

    return self;
}

void
ptc_client_free(PtcClient *self)
{
    if (self == NULL)
        return;
    free(self->source);
    free(self->target);
    free(self->backend);
    free(self->logfile);
    free(self);
}

/* ------------------------------------------------------------------ */
/* Setters and getters                                                 */
/* ------------------------------------------------------------------ */

void
ptc_client_set_mode(PtcClient *self, PtcMode mode)
{
    if (self != NULL)
        self->mode = mode;
}

PtcMode
ptc_client_get_mode(const PtcClient *self)
{
    return self != NULL ? self->mode : PTC_MODE_CLONE;
}

void
ptc_client_set_source(PtcClient *self, const char *source)
{
    if (self != NULL)
        replace_string(&self->source, source);
}

const char *
ptc_client_get_source(const PtcClient *self)
{
    return self != NULL ? self->source : NULL;
}

void
ptc_client_set_target(PtcClient *self, const char *target)
{
    if (self != NULL)
        replace_string(&self->target, target);
}

const char *
ptc_client_get_target(const PtcClient *self)
{
    return self != NULL ? self->target : NULL;
}

void
ptc_client_set_backend(PtcClient *self, const char *backend)
{
    if (self != NULL)
        replace_string(&self->backend, backend);
}

const char *
ptc_client_get_backend(const PtcClient *self)
{
    return self != NULL ? self->backend : NULL;
}

void
ptc_client_set_device_size(PtcClient *self, uint64_t device_size)
{
    if (self != NULL)
        self->device_size = device_size;
}

uint64_t
ptc_client_get_device_size(const PtcClient *self)
{
    return self != NULL ? self->device_size : 0;
}

void
ptc_client_set_debug(PtcClient *self, unsigned int debug)
{
    if (self != NULL)
        self->debug = debug;
}

unsigned int
ptc_client_get_debug(const PtcClient *self)
{
    return self != NULL ? self->debug : 0;
}

void
ptc_client_set_logfile(PtcClient *self, const char *logfile)
{
    if (self != NULL)
        replace_string(&self->logfile, logfile);
}

const char *
ptc_client_get_logfile(const PtcClient *self)
{
    return self != NULL ? self->logfile : NULL;
}

void
ptc_client_set_quiet(PtcClient *self, int quiet)
{
    if (self != NULL)
        self->quiet = quiet != 0;
}

int
ptc_client_get_quiet(const PtcClient *self)
{
    return self != NULL ? self->quiet : 0;
}

void
ptc_client_set_overwrite(PtcClient *self, int overwrite)
{
    if (self != NULL)
        self->overwrite = overwrite != 0;
}

int
ptc_client_get_overwrite(const PtcClient *self)
{
    return self != NULL ? self->overwrite : 0;
}

void
ptc_client_set_check(PtcClient *self, int check)
{
    if (self != NULL)
        self->check = check != 0;
}

int
ptc_client_get_check(const PtcClient *self)
{
    return self != NULL ? self->check : 1;
}

void
ptc_client_set_force(PtcClient *self, int force)
{
    if (self != NULL)
        self->force = force != 0;
}

int
ptc_client_get_force(const PtcClient *self)
{
    return self != NULL ? self->force : 0;
}

/* ------------------------------------------------------------------ */
/* Running                                                             */
/* ------------------------------------------------------------------ */

typedef struct {
    const PtcCallbacks *callbacks;
    PtcCancelFunc       cancel_func;
    void               *cancel_data;
    int                 cancelled;
} PtcRunContext;

static void
ptc_client_engine_progress_cb(unsigned long long copied,
                              unsigned long long total, void *user_data)
{
    PtcRunContext *ctx = user_data;

    if (ctx->callbacks != NULL && ctx->callbacks->progress != NULL)
        ctx->callbacks->progress((uint64_t)copied, (uint64_t)total,
                                 ctx->callbacks->user_data);
}

static int
ptc_client_cancelled_cb(void *user_data)
{
    PtcRunContext *ctx = user_data;
    int cancelled = ctx->cancel_func != NULL &&
                    ctx->cancel_func(ctx->cancel_data) != 0;

    if (cancelled)
        ctx->cancelled = 1;
    return cancelled;
}

/**
 * ptc_client_run_status - turn an engine return code into a PtcStatus.
 */
static int
ptc_client_run_status(int ret, const PtcRunContext *ctx, PtcError *error)
{
    const char *last;
    int status;

    if (ret == 0)
        return PTC_OK;
    if (ret == -2 || ctx->cancelled) {
        ptc_client_set_error(error, PTC_ERR_CANCELLED,
                             "Operation was cancelled.");
        return PTC_ERR_CANCELLED;
    }
    if (error != NULL && error->code != PTC_OK)
        return error->code;

    last = ptc_runtime_last_message();
    status = ptc_runtime_last_status();
    if (last != NULL && last[0] != '\0' && status != PTC_OK) {
        ptc_client_set_error(error, status, "%s", last);
        return status;
    }
    ptc_client_set_error(error, PTC_ERR_FAILED,
                         "Operation failed (code %d)", ret);
    return PTC_ERR_FAILED;
}

static int
ptc_client_run_internal(PtcClient *self,
                        const PtcCallbacks *callbacks,
                        PtcCancelFunc cancel_func,
                        void *cancel_data,
                        PtcError *error)
{
    const ptc_fs_backend *backend = NULL;
    PtcRunContext ctx;
    int ret;

    ctx.callbacks = callbacks;
    ctx.cancel_func = cancel_func;
    ctx.cancel_data = cancel_data;
    ctx.cancelled = 0;

    ptc_opt_init(&opt);

    switch (self->mode) {
    case PTC_MODE_CLONE:
        opt.clone = 1;
        break;
    case PTC_MODE_RESTORE:
        opt.restore = 1;
        break;
    case PTC_MODE_CHKIMG:
        opt.restore = 1;
        opt.chkimg = 1;
        break;
    case PTC_MODE_DD:
        opt.ddd = 1;
        opt.checksum_mode = CSM_NONE;
        break;
    case PTC_MODE_DOMAIN:
        opt.domain = 1;
        break;
    default:
        ptc_client_set_error(error, PTC_ERR_INVALID_ARG,
                             "Unknown mode %d", self->mode);
        return PTC_ERR_INVALID_ARG;
    }

    if (self->source == NULL || self->source[0] == '\0') {
        ptc_client_set_error(error, PTC_ERR_INVALID_ARG,
                             "No source was set for the operation");
        return PTC_ERR_INVALID_ARG;
    }
    if (self->mode != PTC_MODE_CHKIMG &&
        (self->target == NULL || self->target[0] == '\0')) {
        ptc_client_set_error(error, PTC_ERR_INVALID_ARG,
                             "No target was set for the operation");
        return PTC_ERR_INVALID_ARG;
    }

    opt.debug = self->debug;
    opt.quiet = self->quiet;
    opt.overwrite = self->overwrite;
    opt.check = self->check;
    opt.force = self->force;
    opt.device_size = self->device_size;
    opt.logfile = self->logfile;
    opt.source = (char *)self->source;
    opt.target = (char *)self->target;

    if (self->backend != NULL) {
        backend = ptc_fs_backend_lookup(self->backend);
        if (backend == NULL) {
            ptc_client_set_error(error, PTC_ERR_UNKNOWN_BACKEND,
                                 "Unknown filesystem backend '%s'",
                                 self->backend);
            return PTC_ERR_UNKNOWN_BACKEND;
        }
    }

    if (backend == NULL && !opt.restore && !opt.chkimg) {
        backend = ptc_fs_backend_detect(opt.source);
        if (backend == NULL) {
            ptc_client_set_error(error, PTC_ERR_NO_BACKEND,
                                 "Could not detect the filesystem on '%s'",
                                 opt.source != NULL ? opt.source : "");
            return PTC_ERR_NO_BACKEND;
        }
    }

    ret = ptc_engine_run(backend, ptc_client_engine_progress_cb,
                         ptc_client_cancelled_cb, &ctx);
    return ptc_client_run_status(ret, &ctx, error);
}

int
ptc_client_run(PtcClient *self,
               const PtcCallbacks *callbacks,
               PtcCancelFunc cancelled,
               void *cancel_data,
               PtcError *error)
{
    ptc_capture *cap;
    int ret;

    ptc_error_clear(error);
    if (self == NULL) {
        ptc_client_set_error(error, PTC_ERR_INVALID_ARG,
                             "Invalid argument: client is NULL");
        return PTC_ERR_INVALID_ARG;
    }

    if (!ptc_runtime_trylock_operation()) {
        ptc_client_set_error(error, PTC_ERR_BUSY,
                             "Another operation is already running");
        return PTC_ERR_BUSY;
    }

    cap = calloc(1, sizeof(*cap));
    if (cap == NULL) {
        ptc_runtime_unlock_operation();
        ptc_client_set_error(error, PTC_ERR_NOMEM, "not enough memory");
        return PTC_ERR_NOMEM;
    }

    ptc_runtime_capture_push(cap, error);
    ptc_runtime_capture_set_log(cap,
                                callbacks != NULL ? callbacks->log : NULL,
                                callbacks != NULL ? callbacks->user_data
                                                  : NULL);
    if (setjmp(cap->env) == 0) {
        ret = ptc_client_run_internal(self, callbacks, cancelled, cancel_data,
                                      error);
    } else {
        ret = cap->status != PTC_OK ? cap->status : PTC_ERR_FAILED;
    }
    ptc_runtime_capture_pop(cap);
    free(cap);
    ptc_runtime_unlock_operation();
    return ret;
}

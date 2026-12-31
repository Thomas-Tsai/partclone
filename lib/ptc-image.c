/**
 * ptc-image.c - part of libpartclone
 *
 * Copyright (c) 2007~ Thomas Tsai <thomas at nchc org tw>
 *
 * A read-only, introspectable view of a partclone image (see ptc-image.h).
 *
 * The image header is parsed directly here instead of going through the clone
 * engine: reading metadata must never write to the log file, exit the process
 * or touch any data.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include <config.h>

#include <errno.h>
#include <fcntl.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "ptc-image.h"
#include "ptc-util.h"
#include "partclone.h"
#include "ptc-runtime.h"

/* ------------------------------------------------------------------ */
/* Internal structures                                                 */
/* ------------------------------------------------------------------ */

struct PtcImage {
    char          *path;
    char          *version;
    char          *filesystem;
    uint64_t       disk_size;
    uint32_t       sector_size;
};

/* ------------------------------------------------------------------ */
/* Errors                                                              */
/* ------------------------------------------------------------------ */

static void
set_error(PtcError *error, int code, const char *fmt, ...)
{
    va_list ap;

    if (error == NULL)
        return;
    error->code = code;
    va_start(ap, fmt);
    vsnprintf(error->message, sizeof(error->message), fmt, ap);
    va_end(ap);
}

/**
 * ptc_image_load_fd - read the metadata of the image on @fd.
 */
static int
ptc_image_load_fd(PtcImage *self, int fd, PtcError *error)
{
    cmd_opt opt;
    image_desc_v2 pre;
    image_head_v2 head;
    file_system_info fs_info;
    image_options img_opt;
    int r_size;

    ptc_opt_init(&opt);
    opt.debug = 0;

    r_size = read_all(&fd, (char *)&pre, sizeof(pre), &opt);
    if (r_size != (int)sizeof(pre)) {
        set_error(error, PTC_ERR_FORMAT, "unable to read the image header");
        return PTC_ERR_FORMAT;
    }
    if (memcmp(pre.head.magic, IMAGE_MAGIC, IMAGE_MAGIC_SIZE) != 0) {
        set_error(error, PTC_ERR_FORMAT, "not a partclone image");
        return PTC_ERR_FORMAT;
    }
    if (memcmp(pre.head.version, IMAGE_VERSION_0001, IMAGE_VERSION_SIZE) != 0 &&
        memcmp(pre.head.version, IMAGE_VERSION_0002, IMAGE_VERSION_SIZE) != 0) {
        set_error(error, PTC_ERR_UNSUPPORTED, "unsupported image version");
        return PTC_ERR_UNSUPPORTED;
    }
    if (lseek(fd, 0, SEEK_SET) == (off_t)-1) {
        set_error(error, PTC_ERR_IO, "unable to rewind image: %s",
                  strerror(errno));
        return PTC_ERR_IO;
    }

    load_image_desc(&fd, &opt, &head, &fs_info, &img_opt);

    free(self->version);
    self->version = ptc_strndup(pre.head.version, IMAGE_VERSION_SIZE);
    if (self->version == NULL) {
        set_error(error, PTC_ERR_NOMEM, "not enough memory");
        return PTC_ERR_NOMEM;
    }
    self->disk_size = fs_info.device_size;
    self->sector_size = fs_info.block_size;
    free(self->filesystem);
    self->filesystem = ptc_strndup(fs_info.fs, FS_MAGIC_SIZE);
    if (self->filesystem == NULL) {
        set_error(error, PTC_ERR_NOMEM, "not enough memory");
        return PTC_ERR_NOMEM;
    }

    return PTC_OK;
}

/* ------------------------------------------------------------------ */
/* Public API                                                          */
/* ------------------------------------------------------------------ */

PtcImage *
ptc_image_new_from_file(const char *path, PtcError *error)
{
    PtcImage *self = NULL;
    PtcError local_error;
    ptc_capture *cap = NULL;
    int fd = -1;
    int ret;

    if (error == NULL)
        error = &local_error;

    ptc_error_clear(error);
    if (path == NULL) {
        set_error(error, PTC_ERR_INVALID_ARG, "path is NULL");
        return NULL;
    }

    if (!ptc_runtime_trylock_operation()) {
        set_error(error, PTC_ERR_BUSY, "Another operation is already running");
        return NULL;
    }

    fd = open(path, O_RDONLY);
    if (fd < 0) {
        set_error(error, PTC_ERR_IO, "unable to open %s: %s",
                  path, strerror(errno));
        goto fail;
    }

    self = calloc(1, sizeof(*self));
    if (self == NULL) {
        set_error(error, PTC_ERR_NOMEM, "not enough memory");
        goto fail;
    }
    self->path = ptc_strdup(path);
    if (self->path == NULL) {
        set_error(error, PTC_ERR_NOMEM, "not enough memory");
        goto fail;
    }
    self->version = ptc_strdup("");
    if (self->version == NULL) {
        set_error(error, PTC_ERR_NOMEM, "not enough memory");
        goto fail;
    }

    cap = calloc(1, sizeof(*cap));
    if (cap == NULL) {
        set_error(error, PTC_ERR_NOMEM, "not enough memory");
        goto fail;
    }

    ptc_runtime_capture_push(cap, error);
    if (setjmp(cap->env) == 0)
        ret = ptc_image_load_fd(self, fd, error);
    else
        ret = cap->status != PTC_OK ? cap->status : PTC_ERR_FAILED;
    ptc_runtime_capture_pop(cap);
    free(cap);
    cap = NULL;

    if (ret != PTC_OK) {
        if (error->code == PTC_OK)
            set_error(error, ret, "unable to read the image");
        goto fail;
    }

    close(fd);
    ptc_runtime_unlock_operation();
    return self;

fail:
    if (cap != NULL) {
        /* Unwind path if an error happened between push and pop. */
        ptc_runtime_capture_pop(cap);
        free(cap);
    }
    if (fd >= 0)
        close(fd);
    ptc_image_free(self);
    ptc_runtime_unlock_operation();
    return NULL;
}

void
ptc_image_free(PtcImage *image)
{
    if (image == NULL)
        return;
    free(image->path);
    free(image->version);
    free(image->filesystem);
    free(image);
}

const char *
ptc_image_get_version(const PtcImage *self)
{
    return self != NULL ? self->version : NULL;
}

uint64_t
ptc_image_get_disk_size(const PtcImage *self)
{
    return self != NULL ? self->disk_size : 0;
}

uint32_t
ptc_image_get_sector_size(const PtcImage *self)
{
    return self != NULL ? self->sector_size : 0;
}

const char *
ptc_image_get_filesystem(const PtcImage *self)
{
    return self != NULL ? self->filesystem : NULL;
}

const char *
ptc_image_get_path(const PtcImage *self)
{
    return self != NULL ? self->path : NULL;
}

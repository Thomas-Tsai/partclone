/**
 * ptc-util.c - small pure C helpers shared by libpartclone
 *
 * Copyright (c) 2007~ Thomas Tsai <thomas at nchc org tw>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include <config.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ptc-util.h"
#include "ptc-types.h"

void
ptc_error_clear(PtcError *error)
{
    if (error == NULL)
        return;
    error->code = PTC_OK;
    error->message[0] = '\0';
}

const char *
ptc_status_name(int status)
{
    switch (status) {
    case PTC_OK:                  return "ok";
    case PTC_ERR_FAILED:          return "failed";
    case PTC_ERR_IO:              return "io-error";
    case PTC_ERR_CANCELLED:       return "cancelled";
    case PTC_ERR_INVALID_ARG:     return "invalid-argument";
    case PTC_ERR_NOMEM:           return "out-of-memory";
    case PTC_ERR_UNKNOWN_BACKEND: return "unknown-backend";
    case PTC_ERR_NO_BACKEND:      return "no-backend";
    case PTC_ERR_FORMAT:          return "bad-format";
    case PTC_ERR_UNSUPPORTED:     return "unsupported";
    case PTC_ERR_BUSY:            return "busy";
    default:                      return "unknown";
    }
}

char *
ptc_strdup(const char *s)
{
    if (s == NULL)
        return NULL;
    return ptc_strndup(s, strlen(s));
}

char *
ptc_strndup(const char *s, size_t n)
{
    size_t len;
    char *copy;

    if (s == NULL)
        return NULL;

    len = strnlen(s, n);
    copy = malloc(len + 1);
    if (copy == NULL)
        return NULL;
    memcpy(copy, s, len);
    copy[len] = '\0';
    return copy;
}

char *
ptc_asprintf(const char *fmt, ...)
{
    va_list ap, ap_copy;
    char *out;
    int n;

    va_start(ap, fmt);
    va_copy(ap_copy, ap);
    n = vsnprintf(NULL, 0, fmt, ap_copy);
    va_end(ap_copy);
    if (n < 0) {
        va_end(ap);
        return NULL;
    }

    out = malloc((size_t)n + 1);
    if (out != NULL)
        vsnprintf(out, (size_t)n + 1, fmt, ap);
    va_end(ap);
    return out;
}

char *
ptc_dirname_dup(const char *path)
{
    size_t len;
    size_t i;

    if (path == NULL)
        return NULL;

    len = strlen(path);
    while (len > 1 && path[len - 1] == '/')
        len--;
    if (len == 0)
        return ptc_strndup(".", 1);

    for (i = len; i > 0; i--) {
        if (path[i - 1] == '/')
            break;
    }
    if (i == 0)
        return ptc_strndup(".", 1);
    if (i == 1)
        return ptc_strndup("/", 1);
    return ptc_strndup(path, i - 1);
}

void
ptc_buf_init(ptc_buf *buf)
{
    buf->data = malloc(1);
    buf->len = 0;
    buf->cap = buf->data != NULL ? 1 : 0;
    if (buf->data != NULL)
        buf->data[0] = '\0';
}

void
ptc_buf_free(ptc_buf *buf)
{
    free(buf->data);
    buf->data = NULL;
    buf->len = 0;
    buf->cap = 0;
}

static int
ptc_buf_reserve(ptc_buf *buf, size_t extra)
{
    size_t need, cap;
    char *data;

    if (buf->data == NULL) {
        ptc_buf_init(buf);
        if (buf->data == NULL)
            return -1;
    }
    if (extra > SIZE_MAX - buf->len - 1)
        return -1;

    need = buf->len + extra + 1;
    if (need <= buf->cap)
        return 0;

    cap = buf->cap != 0 ? buf->cap : 1;
    while (cap < need) {
        if (cap > SIZE_MAX / 2) {
            cap = need;
            break;
        }
        cap *= 2;
    }

    data = realloc(buf->data, cap);
    if (data == NULL)
        return -1;
    buf->data = data;
    buf->cap = cap;
    return 0;
}

int
ptc_buf_append(ptc_buf *buf, const char *s)
{
    size_t len = strlen(s);

    if (ptc_buf_reserve(buf, len) != 0)
        return -1;
    memcpy(buf->data + buf->len, s, len + 1);
    buf->len += len;
    return 0;
}

int
ptc_buf_append_c(ptc_buf *buf, char c)
{
    if (ptc_buf_reserve(buf, 1) != 0)
        return -1;
    buf->data[buf->len++] = c;
    buf->data[buf->len] = '\0';
    return 0;
}

int
ptc_buf_appendf(ptc_buf *buf, const char *fmt, ...)
{
    va_list ap, ap_copy;
    int n, rc;

    va_start(ap, fmt);
    va_copy(ap_copy, ap);
    n = vsnprintf(NULL, 0, fmt, ap_copy);
    va_end(ap_copy);
    if (n < 0) {
        va_end(ap);
        return -1;
    }

    rc = ptc_buf_reserve(buf, (size_t)n);
    if (rc == 0)
        vsnprintf(buf->data + buf->len, (size_t)n + 1, fmt, ap);
    va_end(ap);
    if (rc != 0)
        return -1;
    buf->len += (size_t)n;
    return 0;
}

/**
 * ptc-util.h - small pure C helpers shared by libpartclone
 *
 * Copyright (c) 2007~ Thomas Tsai <thomas at nchc org tw>
 *
 * These helpers replace the handful of GLib utilities (g_strdup_printf,
 * g_strndup, g_path_get_dirname, GString) the core library used to depend on.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#ifndef PTC_UTIL_H
#define PTC_UTIL_H

#include <stdarg.h>
#include <stddef.h>

/**
 * ptc_strdup:
 * @s: string to copy.
 *
 * Returns: (transfer full) (nullable): an allocated copy, or %NULL.
 */
char *ptc_strdup(const char *s);

/**
 * ptc_strndup:
 * @s: string to copy.
 * @n: maximum number of bytes to copy.
 *
 * Pure C replacement for g_strndup().  Always NUL terminates.
 *
 * Returns: (transfer full) (nullable): the copy, or %NULL on allocation failure.
 */
char *ptc_strndup(const char *s, size_t n);

/**
 * ptc_asprintf:
 * @fmt: printf style format string.
 * @...: format arguments.
 *
 * Pure C replacement for g_strdup_printf().
 *
 * Returns: (transfer full) (nullable): the formatted string, or %NULL on
 * allocation failure.
 */
char *ptc_asprintf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/**
 * ptc_dirname_dup:
 * @path: a path.
 *
 * Pure C replacement for g_path_get_dirname().
 *
 * Returns: (transfer full) (nullable): the directory component, or %NULL on
 * allocation failure.
 */
char *ptc_dirname_dup(const char *path);

/**
 * ptc_buf:
 * @data: NUL terminated buffer (owned).
 * @len: number of bytes before the terminating NUL.
 * @cap: allocated size of @data.
 *
 * A tiny growable string buffer replacing GString.
 */
typedef struct {
    char  *data;
    size_t len;
    size_t cap;
} ptc_buf;

void ptc_buf_init(ptc_buf *buf);
void ptc_buf_free(ptc_buf *buf);
int  ptc_buf_append(ptc_buf *buf, const char *s);
int  ptc_buf_append_c(ptc_buf *buf, char c);
int  ptc_buf_appendf(ptc_buf *buf, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));

#endif /* PTC_UTIL_H */

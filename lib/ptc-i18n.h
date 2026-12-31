/**
 * ptc-i18n.h - gettext glue for libpartclone (no GLib dependency)
 *
 * Copyright (c) 2007~ Thomas Tsai <thomas at nchc org tw>
 *
 * Replaces <glib/gi18n-lib.h>.  Translation calls use libintl's dgettext()
 * directly when NLS is enabled; otherwise they fall back to the identity
 * macro so the rest of the code compiles unchanged.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#ifndef PTC_I18N_H
#define PTC_I18N_H

#include <config.h>

#ifdef ENABLE_NLS
#include <libintl.h>

#ifndef _
#define _(String) dgettext(GETTEXT_PACKAGE, (String))
#endif
#ifndef N_
#define N_(String) (String)
#endif
#else /* !ENABLE_NLS */

#ifndef _
#define _(String) (String)
#endif
#ifndef N_
#define N_(String) (String)
#endif

static inline char *
bindtextdomain(const char *domainname, const char *dirname)
{
    (void)domainname;
    (void)dirname;
    return NULL;
}

static inline char *
textdomain(const char *domainname)
{
    (void)domainname;
    return NULL;
}

static inline char *
bind_textdomain_codeset(const char *domainname, const char *codeset)
{
    (void)domainname;
    (void)codeset;
    return NULL;
}

#endif /* ENABLE_NLS */

#endif /* PTC_I18N_H */

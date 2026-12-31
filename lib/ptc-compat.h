/**
 * ptc-compat.h - forced compatibility header for library/plugin sources
 *
 * Copyright (c) 2007~ Thomas Tsai <thomas at nchc org tw>
 *
 * This header is force included (-include) when the core library and the
 * filesystem backend plugins are compiled.  It redirects direct exit() and
 * abort() calls to the runtime: when an operation is running inside a capture
 * boundary the call records a structured error and unwinds to the API caller;
 * otherwise (the command line tools) it falls through to libc and preserves
 * the historical process exit behaviour.
 */

#ifndef PTC_COMPAT_H
#define PTC_COMPAT_H

/* The header is force included into assembly sources as well; the exit/abort
 * redirection is only meaningful for C and C++. */
#if !defined(__ASSEMBLER__)

#ifdef __cplusplus
extern "C" {
#endif

void ptc_runtime_exit(int status) __attribute__((noreturn));
void ptc_runtime_abort(void) __attribute__((noreturn));

#ifdef __cplusplus
}
#endif

#define exit ptc_runtime_exit
#define abort ptc_runtime_abort

#endif /* !__ASSEMBLER__ */

#endif /* PTC_COMPAT_H */

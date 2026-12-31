/**
 * engine.h - part of libpartclone
 *
 * Copyright (c) 2007~ Thomas Tsai <thomas at nchc org tw>
 *
 * The partclone clone/restore engine.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#ifndef PTC_ENGINE_H
#define PTC_ENGINE_H

#include <stdint.h>

#include "partclone.h"
#include "ptc-fs-backend.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * ptc_progress_func:
 * @copied: number of blocks copied so far.
 * @total: total number of blocks.
 * @user_data: (closure): user data.
 *
 * Progress callback invoked from the progress thread while the engine runs.
 */
typedef void (*ptc_progress_func)(unsigned long long copied,
                                  unsigned long long total,
                                  void *user_data);

/**
 * ptc_cancel_func:
 * @user_data: (closure): user data.
 *
 * Cancellation callback polled by the engine between block strips.  When it
 * returns %TRUE the operation is aborted as soon as possible and the engine
 * returns a negative value (the target is left incomplete).  It may be called
 * from the thread that runs the engine; it must be cheap and must not block.
 *
 * Returns: %TRUE when the caller wants to abort the operation.
 */
typedef int (*ptc_cancel_func)(void *user_data);

/**
 * ptc_engine_run:
 * @backend: (nullable): filesystem backend to use for clone/dd/domain modes.
 * @progress: (nullable): progress callback.
 * @cancelled: (nullable): cancellation callback.
 * @user_data: (closure): data passed to @progress and @cancelled.
 *
 * Runs the clone/restore engine using the global #cmd_opt (see ptc_parse_options()
 * or set the fields directly).  #fs_opt is initialised from #cmd_opt.
 *
 * When @cancelled returns %TRUE the operation is aborted at the next block
 * boundary and the target (image or device) is left incomplete.
 *
 * Returns: 0 on success, -1 on failure, -2 when cancelled.
 */
int ptc_engine_run(const ptc_fs_backend *backend,
                   ptc_progress_func progress,
                   ptc_cancel_func cancelled,
                   void *user_data);

/**
 * ptc_engine_run_named:
 * @backend_name: (nullable): backend name, or %NULL.
 * @progress: (nullable): progress callback.
 * @cancelled: (nullable): cancellation callback.
 * @user_data: (closure): data passed to @progress and @cancelled.
 *
 * Convenience wrapper around ptc_engine_run() that looks @backend_name up in the
 * backend registry.
 *
 * Returns: 0 on success, -1 on failure, -2 when cancelled.
 */
int ptc_engine_run_named(const char *backend_name,
                         ptc_progress_func progress,
                         ptc_cancel_func cancelled,
                         void *user_data);

#ifdef __cplusplus
}
#endif

#endif /* PTC_ENGINE_H */

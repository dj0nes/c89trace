/*
 * c89trace.h — Chrome Trace Format profiler
 *
 * Outputs JSON readable by chrome://tracing and ui.perfetto.dev.
 * C89 compatible. Single-threaded.
 *
 * Two init modes:
 *   c89trace_init(path)                — stream to disk (real-time, may stall)
 *   c89trace_init_buffered(path, size) — buffer in RAM, dump at shutdown
 *
 * In streaming mode, each event automatically records its own I/O cost
 * as a "trace_write_us" counter track, so filesystem flush spikes are
 * visible in the trace itself.
 *
 * Platforms:
 *   Win32  — QueryPerformanceCounter (microsecond precision)
 *   POSIX  — clock_gettime(CLOCK_MONOTONIC)
 *
 * Usage:
 *   c89trace_init_buffered("trace.json", 16 * 1024 * 1024);
 *   c89trace_set_process_name("My App");
 *   while (running) {
 *     c89trace_begin("frame");
 *       c89trace_begin("update");
 *       ...
 *       c89trace_end();
 *     c89trace_end();
 *     c89trace_counter("FPS", fps);
 *   }
 *   c89trace_shutdown();
 */

#ifndef C89TRACE_H
#define C89TRACE_H

#include <stddef.h> /* size_t */

/* Initialize tracing in streaming mode (writes to disk as events occur).
 * I/O cost is visible as "trace_write_us" counter in the trace. */
void c89trace_init(const char *json_path);

/* Initialize tracing in buffered mode. Events accumulate in a malloc'd
 * buffer of buffer_size bytes, written to json_path at shutdown.
 * Zero filesystem I/O during recording. Data lost on crash. */
void c89trace_init_buffered(const char *json_path, size_t buffer_size);

/* Finalize and close/write the trace file. */
void c89trace_shutdown(void);

/* Begin a duration event. Calls nest automatically. */
void c89trace_begin(const char *name);

/* End the most recent duration event. */
void c89trace_end(void);

/* Limit emitted duration-event nesting. -1 (the default) is unlimited;
 * 2 emits spans at logical depths 0 and 1. Configure before recording
 * spans. Counters and metadata are never limited. */
void c89trace_set_max_span_depth(int levels);

/* Begin/end a duration event that ignores c89trace_set_max_span_depth
 * and does not itself count toward the nesting depth seen by ordinary
 * c89trace_begin/c89trace_end calls made while it is open. Use this for
 * a small, deliberately curated span that must stay visible regardless
 * of how deep its call site sits in the ordinary nesting -- e.g. a
 * named span many stack frames below a depth-limited "render" span --
 * without raising the depth limit and thereby re-admitting every other
 * span at that depth. Pair every begin_shallow with exactly one
 * end_shallow; do not interleave with a call that changes the ordinary
 * depth in a way that would leave the two mismatched. */
void c89trace_begin_shallow(const char *name);
void c89trace_end_shallow(void);

/* Record a counter value (shows as a graph track in Perfetto). */
void c89trace_counter(const char *name, double value);

/* Record a counter with two values on the same track. */
void c89trace_counter2(const char *name,
                    const char *key1, double val1,
                    const char *key2, double val2);

/* Set process/thread display names in the trace viewer. */
void c89trace_set_process_name(const char *name);
void c89trace_set_thread_name(const char *name);

/* Returns 1 if tracing is active, 0 otherwise. */
int c89trace_is_active(void);

/* Shared per-frame sampling flag. Does NOT itself gate c89trace_begin/end/
 * counter/counter2 -- some callers of this library (e.g. mw2's
 * net_client.c) trace on their own independent enable flag and must not be
 * silently suppressed by render-frame sampling. A caller that wants its own
 * emissions to respect render-frame sampling reads c89trace_frame_sampled()
 * and skips its own c89trace_* calls when it is 0 -- see brender_2/drivers/
 * rage_win's per-file ATI_TRACE_* macros, the motivating case: those files
 * call c89trace_begin/counter directly with no frame-aware wrapper of their
 * own, which is why an ATI capture stayed full size under --trace-sample.
 * Defaults to 1 (sampled) so a caller that never touches this is
 * unaffected. Set once per frame by BrRenderTraceSetSampled, which forwards
 * here. */
void c89trace_set_frame_sampled(int sampled);
int c89trace_frame_sampled(void);

/* Buffered mode only. Returns the number of events discarded because the
 * buffer filled up. c89trace_shutdown() always writes this into the trace
 * as a "trace_dropped_events" counter event (even when it is zero), using
 * capacity reserved for exactly that purpose -- overflow never silently
 * produces a trace that looks complete. Valid to call any time; reset to 0
 * by c89trace_init/c89trace_init_buffered. */
unsigned long c89trace_dropped_event_count(void);

/* --- Timer backend (platform-specific) --------------------------------- */

/* Returns elapsed microseconds since an arbitrary epoch.
 * The default implementation uses QPC on Windows, clock_gettime on POSIX.
 * Override by defining TRACE_CUSTOM_TIMER and providing c89trace_now_us(). */
double c89trace_now_us(void);

#endif /* C89TRACE_H */

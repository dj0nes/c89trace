/*
 * c89trace.h — Chrome Trace Format profiler
 *
 * Outputs JSON readable by chrome://tracing and ui.perfetto.dev.
 * C89 compatible. Single-threaded. No allocations.
 *
 * Platforms:
 *   Win32  — QueryPerformanceCounter (microsecond precision)
 *   POSIX  — clock_gettime(CLOCK_MONOTONIC)
 *
 * Usage:
 *   trace_init("trace.json");
 *   trace_set_process_name("My App");
 *   while (running) {
 *     trace_begin("frame");
 *       trace_begin("update");
 *       ...
 *       trace_end();
 *     trace_end();
 *     trace_counter("FPS", fps);
 *   }
 *   trace_shutdown();
 */

#ifndef C89TRACE_H
#define C89TRACE_H

/* Initialize tracing to the given file path. */
void trace_init(const char *json_path);

/* Finalize and close the trace file. */
void trace_shutdown(void);

/* Begin a duration event. Calls nest automatically. */
void trace_begin(const char *name);

/* End the most recent duration event. */
void trace_end(void);

/* Record a counter value (shows as a graph track in Perfetto). */
void trace_counter(const char *name, double value);

/* Record a counter with two values on the same track. */
void trace_counter2(const char *name,
                    const char *key1, double val1,
                    const char *key2, double val2);

/* Set process/thread display names in the trace viewer. */
void trace_set_process_name(const char *name);
void trace_set_thread_name(const char *name);

/* Returns 1 if tracing is active, 0 otherwise. */
int trace_is_active(void);

/* --- Timer backend (platform-specific) --------------------------------- */

/* Returns elapsed microseconds since an arbitrary epoch.
 * The default implementation uses QPC on Windows, clock_gettime on POSIX.
 * Override by defining TRACE_CUSTOM_TIMER and providing trace_now_us(). */
double trace_now_us(void);

#endif /* C89TRACE_H */

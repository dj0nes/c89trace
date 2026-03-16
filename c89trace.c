/*
 * c89trace.c — Chrome Trace Format profiler
 *
 * Streams JSON events directly to a FILE*. No buffering, no threading.
 * Platform timer is abstracted: define TRACE_CUSTOM_TIMER and provide
 * your own trace_now_us() to override.
 */

#include "c89trace.h"
#include <stdio.h>

/* ------------------------------------------------------------------ */
/* Platform timer                                                      */
/* ------------------------------------------------------------------ */

#ifndef TRACE_CUSTOM_TIMER

#if defined(_WIN32) || defined(__WINDOWS__)

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static LARGE_INTEGER s_qpc_freq;
static LARGE_INTEGER s_qpc_start;
static int s_timer_ready = 0;

static void timer_init(void) {
  QueryPerformanceFrequency(&s_qpc_freq);
  QueryPerformanceCounter(&s_qpc_start);
  s_timer_ready = 1;
}

double trace_now_us(void) {
  LARGE_INTEGER now;
  if (!s_timer_ready)
    timer_init();
  QueryPerformanceCounter(&now);
  return (double)(now.QuadPart - s_qpc_start.QuadPart) * 1000000.0
       / (double)s_qpc_freq.QuadPart;
}

#elif defined(__APPLE__) || defined(__linux__) || defined(__unix__)

#include <time.h>

static struct timespec s_ts_start;
static int s_timer_ready = 0;

static void timer_init(void) {
  clock_gettime(CLOCK_MONOTONIC, &s_ts_start);
  s_timer_ready = 1;
}

double trace_now_us(void) {
  struct timespec now;
  if (!s_timer_ready)
    timer_init();
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (double)(now.tv_sec - s_ts_start.tv_sec) * 1000000.0
       + (double)(now.tv_nsec - s_ts_start.tv_nsec) / 1000.0;
}

#else
#error "trace.c: unsupported platform — define TRACE_CUSTOM_TIMER and provide trace_now_us()"
#endif

#endif /* TRACE_CUSTOM_TIMER */

/* ------------------------------------------------------------------ */
/* JSON output                                                         */
/* ------------------------------------------------------------------ */

static FILE *s_fp = NULL;
static int s_first_event = 1;

static void trace_sep(void) {
  if (s_first_event)
    s_first_event = 0;
  else if (s_fp)
    fputs(",\n", s_fp);
}

void trace_init(const char *json_path) {
  if (s_fp)
    return;
  s_fp = fopen(json_path, "w");
  if (!s_fp)
    return;
  s_first_event = 1;
  fputs("[\n", s_fp);
  /* Reset timer baseline to trace start */
#ifndef TRACE_CUSTOM_TIMER
  timer_init();
#endif
}

void trace_shutdown(void) {
  if (!s_fp)
    return;
  fputs("\n]\n", s_fp);
  fclose(s_fp);
  s_fp = NULL;
}

void trace_begin(const char *name) {
  double ts;
  if (!s_fp)
    return;
  ts = trace_now_us();
  trace_sep();
  fprintf(s_fp,
    "{\"ph\":\"B\",\"name\":\"%s\",\"ts\":%.0f,\"pid\":1,\"tid\":1}",
    name, ts);
}

void trace_end(void) {
  double ts;
  if (!s_fp)
    return;
  ts = trace_now_us();
  trace_sep();
  fprintf(s_fp,
    "{\"ph\":\"E\",\"ts\":%.0f,\"pid\":1,\"tid\":1}",
    ts);
}

void trace_counter(const char *name, double value) {
  double ts;
  if (!s_fp)
    return;
  ts = trace_now_us();
  trace_sep();
  fprintf(s_fp,
    "{\"ph\":\"C\",\"name\":\"%s\",\"ts\":%.0f,\"pid\":1,\"tid\":1,"
    "\"args\":{\"%s\":%.2f}}",
    name, ts, name, value);
}

void trace_counter2(const char *name,
                    const char *key1, double val1,
                    const char *key2, double val2) {
  double ts;
  if (!s_fp)
    return;
  ts = trace_now_us();
  trace_sep();
  fprintf(s_fp,
    "{\"ph\":\"C\",\"name\":\"%s\",\"ts\":%.0f,\"pid\":1,\"tid\":1,"
    "\"args\":{\"%s\":%.2f,\"%s\":%.2f}}",
    name, ts, key1, val1, key2, val2);
}

void trace_set_process_name(const char *name) {
  if (!s_fp)
    return;
  trace_sep();
  fprintf(s_fp,
    "{\"ph\":\"M\",\"name\":\"process_name\",\"pid\":1,\"tid\":1,"
    "\"args\":{\"name\":\"%s\"}}",
    name);
}

void trace_set_thread_name(const char *name) {
  if (!s_fp)
    return;
  trace_sep();
  fprintf(s_fp,
    "{\"ph\":\"M\",\"name\":\"thread_name\",\"pid\":1,\"tid\":1,"
    "\"args\":{\"name\":\"%s\"}}",
    name);
}

int trace_is_active(void) {
  return s_fp != NULL;
}

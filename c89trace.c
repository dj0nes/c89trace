/*
 * c89trace.c — Chrome Trace Format profiler
 *
 * Two modes:
 *   Streaming — c89trace_init(path): writes JSON to disk as events occur.
 *               Low memory, but filesystem flushes can stall the app.
 *   Buffered  — c89trace_init_buffered(path, size): events accumulate in
 *               a malloc'd buffer, written to disk at c89trace_shutdown().
 *               Zero I/O during recording, but loses data on crash.
 *
 * Self-instrumentation: each event records how long its own I/O took
 * (the fprintf or memcpy). Emitted as a "trace_write_us" counter track.
 * In buffered mode this is near-zero; in streaming mode it shows the
 * FAT32/NTFS flush spikes that cause stalls.
 *
 * Platform timer is abstracted: define TRACE_CUSTOM_TIMER and provide
 * your own c89trace_now_us() to override.
 */

#include "c89trace.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* Platform timer                                                      */
/* ------------------------------------------------------------------ */

#ifndef TRACE_CUSTOM_TIMER

#if defined(_WIN32) || defined(__WINDOWS__)

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/*
 * Use RDTSC for timestamps instead of QueryPerformanceCounter.
 *
 * On Win98 hardware, QPC reads the ACPI PM timer over the PCI bus:
 * ~4000 ns per call. RDTSC reads the CPU cycle counter: ~10-20 cycles.
 *
 * We calibrate once at init (20 ms Sleep comparing RDTSC ticks to QPC
 * ticks) to get cycles-per-microsecond, then use raw RDTSC for every
 * subsequent timestamp. The 20 ms pause happens before recording starts
 * so it does not appear in the trace.
 *
 * Caveats: RDTSC is only reliable on single-core, fixed-frequency CPUs.
 * Win98 on Pentium II/III hardware with no frequency scaling is ideal.
 * On multi-core or power-managed systems use TRACE_CUSTOM_TIMER instead.
 */

#if defined(__WATCOMC__)
/* Watcom inline: emit the RDTSC opcode (0F 31), return EDX:EAX as __int64 */
static unsigned __int64 c89trace_rdtsc_(void);
#pragma aux c89trace_rdtsc_ = "db 0Fh, 31h" value [edx eax] modify exact [edx eax];
#elif defined(_MSC_VER)
#include <intrin.h>
#define c89trace_rdtsc_() ((unsigned __int64)__rdtsc())
#else
/* Compiler doesn't support RDTSC inline — fall back to QPC */
#define C89TRACE_QPC_FALLBACK
#endif

#ifndef C89TRACE_QPC_FALLBACK

static double          s_cycles_per_us;
static unsigned __int64 s_tsc_start;
static int             s_timer_ready = 0;

static void c89trace_timer_init_(void) {
  LARGE_INTEGER qf, q0, q1;
  unsigned __int64 t0, t1;
  double elapsed_s;
  QueryPerformanceFrequency(&qf);
  QueryPerformanceCounter(&q0);
  t0 = c89trace_rdtsc_();
  Sleep(20);  /* 20 ms: short enough not to stall startup, accurate enough for tracing */
  QueryPerformanceCounter(&q1);
  t1 = c89trace_rdtsc_();
  elapsed_s     = (double)(q1.QuadPart - q0.QuadPart) / (double)qf.QuadPart;
  s_cycles_per_us = (double)(t1 - t0) / elapsed_s / 1000000.0;
  s_tsc_start   = t0;
  s_timer_ready = 1;
}

double c89trace_now_us(void) {
  if (!s_timer_ready)
    c89trace_timer_init_();
  return (double)(c89trace_rdtsc_() - s_tsc_start) / s_cycles_per_us;
}

#else /* C89TRACE_QPC_FALLBACK */

static LARGE_INTEGER s_qpc_freq;
static LARGE_INTEGER s_qpc_start;
static int s_timer_ready = 0;

static void c89trace_timer_init_(void) {
  QueryPerformanceFrequency(&s_qpc_freq);
  QueryPerformanceCounter(&s_qpc_start);
  s_timer_ready = 1;
}

double c89trace_now_us(void) {
  LARGE_INTEGER now;
  if (!s_timer_ready)
    c89trace_timer_init_();
  QueryPerformanceCounter(&now);
  return (double)(now.QuadPart - s_qpc_start.QuadPart) * 1000000.0
       / (double)s_qpc_freq.QuadPart;
}

#endif /* C89TRACE_QPC_FALLBACK */

#elif defined(__APPLE__) || defined(__linux__) || defined(__unix__)

#include <time.h>

static struct timespec s_ts_start;
static int s_timer_ready = 0;

static void c89trace_timer_init_(void) {
  clock_gettime(CLOCK_MONOTONIC, &s_ts_start);
  s_timer_ready = 1;
}

double c89trace_now_us(void) {
  struct timespec now;
  if (!s_timer_ready)
    c89trace_timer_init_();
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (double)(now.tv_sec - s_ts_start.tv_sec) * 1000000.0
       + (double)(now.tv_nsec - s_ts_start.tv_nsec) / 1000.0;
}

#else
#error "trace.c: unsupported platform — define TRACE_CUSTOM_TIMER and provide c89trace_now_us()"
#endif

#endif /* TRACE_CUSTOM_TIMER */

/* ------------------------------------------------------------------ */
/* Output state                                                        */
/* ------------------------------------------------------------------ */

static FILE *s_fp = NULL;
static int s_first_event = 1;
static int s_max_span_depth = -1;
static int s_span_depth = 0;
static int s_frame_sampled = 1;

/* Buffered mode state */
static char *s_buf = NULL;
static size_t s_buf_size = 0;
static size_t s_buf_used = 0;
static const char *s_deferred_path = NULL;

/* Bytes held back from ordinary events so the dropped-event tally written
 * at shutdown always has room, even when the buffer is already full. Sized
 * generously above the longest possible tally event
 * ({"ph":"C","name":"trace_dropped_events","ts":<20 digits>,"pid":1,"tid":1,
 * "args":{"count":<20 digits>}}, well under 128 bytes) plus its leading
 * ",\n". */
#define C89TRACE_TAIL_RESERVE_BYTES 256

/* Buffered mode only: count of events c89trace_emit_ discarded because the
 * reserved-tail-adjusted buffer was full. c89trace_shutdown() writes this
 * into the trace itself so a truncated capture announces itself instead of
 * looking complete. */
static unsigned long s_dropped_events = 0;

/* Format scratch buffer (single-threaded, so static is fine) */
static char s_fmt[512];

/* ------------------------------------------------------------------ */
/* Common emit path                                                    */
/* ------------------------------------------------------------------ */

/*
 * Emit a pre-formatted JSON line. Handles separator, measures I/O cost,
 * and appends a trace_write_us counter event (without recursing).
 */
static int s_in_emit = 0; /* prevent recursion from self-trace */

static void c89trace_emit_len_(const char *json, size_t len);

static void c89trace_emit_(const char *json) {
  c89trace_emit_len_(json, strlen(json));
}

static void c89trace_emit_len_(const char *json, size_t len) {
  double t0, t1, write_us;
  int do_self_trace;

  do_self_trace = !s_in_emit;
  s_in_emit = 1;

  if (s_buf) {
    /* Buffered mode: memcpy into buffer. Ordinary events are capped at
     * s_buf_size minus the reserved tail, not s_buf_size itself, so the
     * dropped-event tally c89trace_shutdown() writes always fits. */
    if (s_buf_size > C89TRACE_TAIL_RESERVE_BYTES &&
        s_buf_used + len + 3 < s_buf_size - C89TRACE_TAIL_RESERVE_BYTES) {
      if (!s_first_event) {
        memcpy(s_buf + s_buf_used, ",\n", 2);
        s_buf_used += 2;
      }
      s_first_event = 0;
      memcpy(s_buf + s_buf_used, json, len);
      s_buf_used += len;
    } else {
      s_dropped_events++;
    }
    /* memcpy cost is negligible, skip self-trace in buffered mode */
  } else if (s_fp) {
    /* Streaming mode: fprintf to disk, measure I/O cost */
    t0 = c89trace_now_us();

    if (s_first_event)
      s_first_event = 0;
    else
      fputs(",\n", s_fp);
    fwrite(json, 1, len, s_fp);

    t1 = c89trace_now_us();
    write_us = t1 - t0;

    /* Self-trace: emit I/O cost as a counter (non-recursive) */
    if (do_self_trace && write_us > 0.0) {
      sprintf(s_fmt,
        "{\"ph\":\"C\",\"name\":\"trace_write_us\",\"ts\":%lu,"
        "\"pid\":1,\"tid\":1,\"args\":{\"us\":%.1f}}", (unsigned long)t1, write_us);
      c89trace_emit_(s_fmt);
    }
  }

  if (do_self_trace)
    s_in_emit = 0;
}

/* ------------------------------------------------------------------ */
/* Init / shutdown                                                     */
/* ------------------------------------------------------------------ */

void c89trace_init(const char *json_path) {
  if (s_fp || s_buf)
    return;
  s_span_depth = 0;
  s_dropped_events = 0;
  s_fp = fopen(json_path, "w");
  if (!s_fp)
    return;
  s_first_event = 1;
  fputs("[\n", s_fp);
#ifndef TRACE_CUSTOM_TIMER
  c89trace_timer_init_();
#endif
}

void c89trace_init_buffered(const char *json_path, size_t buffer_size) {
  if (s_fp || s_buf)
    return;
  s_span_depth = 0;
  s_dropped_events = 0;
  s_buf = (char *)malloc(buffer_size);
  if (!s_buf)
    return;
  s_buf_size = buffer_size;
  s_buf_used = 0;
  s_deferred_path = json_path;
  s_first_event = 1;
  /* Opening bracket written into buffer */
  memcpy(s_buf, "[\n", 2);
  s_buf_used = 2;
#ifndef TRACE_CUSTOM_TIMER
  c89trace_timer_init_();
#endif
}

/* Buffered mode only: number of events discarded by c89trace_emit_ because
 * the buffer (minus its reserved tail) was full. c89trace_shutdown() writes
 * this into the trace as a counter event before the tally is reset by the
 * next c89trace_init_buffered(). */
unsigned long c89trace_dropped_event_count(void) {
  return s_dropped_events;
}

/* Writes the dropped-event tally directly into the reserved tail rather
 * than through c89trace_emit_: the ordinary path caps itself at
 * s_buf_size minus the reserve precisely so this write always has room,
 * and going through c89trace_emit_ here would let it be dropped by the
 * same cap it exists to survive. Always written, even at zero, so its
 * absence never has to be read as "nothing was dropped". */
static void c89trace_write_dropped_tail_(void) {
  char tail[C89TRACE_TAIL_RESERVE_BYTES];
  int tail_len;
  unsigned long ts;

  ts = (unsigned long)c89trace_now_us();
  tail_len = sprintf(tail,
    "%s{\"ph\":\"C\",\"name\":\"trace_dropped_events\",\"ts\":%lu,"
    "\"pid\":1,\"tid\":1,\"args\":{\"count\":%lu}}",
    s_first_event ? "" : ",\n", ts, s_dropped_events);
  if (tail_len > 0 && (size_t)tail_len < s_buf_size - s_buf_used) {
    memcpy(s_buf + s_buf_used, tail, (size_t)tail_len);
    s_buf_used += (size_t)tail_len;
    s_first_event = 0;
  }
}

/* Watcom's CRT (and the Win9x WriteFile beneath it) has been observed to
 * corrupt a single fwrite() call once the byte count climbs past roughly
 * 32-34MB: bytes up to that point land correctly, everything past it comes
 * back as zero padding followed by unrelated memory on readback, with no
 * error return from fwrite() to flag it. A 100-frame --trace-sample buffer
 * (roughly 1MB/frame) crosses that line easily, so the single big fwrite()
 * that used to sit here silently produced multi-hundred-MB files whose
 * tail was garbage -- discovered via the 2026-09-01 ATI sampled-trace
 * capture. Writing in bounded chunks, checking each fwrite()'s own return
 * count rather than trusting the requested length, keeps every write
 * inside whatever the real ceiling is and stops mid-buffer if the OS ever
 * legitimately short-writes. */
#define C89TRACE_WRITE_CHUNK_BYTES ((size_t)(1 * 1024 * 1024))

static int c89trace_write_chunked_(FILE *fp, const char *buf, size_t len) {
  size_t off = 0;
  while (off < len) {
    size_t want = len - off;
    size_t chunk = want < C89TRACE_WRITE_CHUNK_BYTES ? want : C89TRACE_WRITE_CHUNK_BYTES;
    size_t wrote = fwrite(buf + off, 1, chunk, fp);
    if (wrote == 0)
      return 0; /* short write / error: stop rather than silently drop the rest */
    off += wrote;
  }
  return 1;
}

void c89trace_shutdown(void) {
  if (s_buf) {
    FILE *fp;
    c89trace_write_dropped_tail_();
    /* Buffered mode: write entire buffer to disk now */
    fp = fopen(s_deferred_path, "wb");
    if (fp) {
      c89trace_write_chunked_(fp, s_buf, s_buf_used);
      fputs("\n]\n", fp);
      fclose(fp);
    }
    free(s_buf);
    s_buf = NULL;
    s_buf_size = 0;
    s_buf_used = 0;
    s_deferred_path = NULL;
  } else if (s_fp) {
    fputs("\n]\n", s_fp);
    fclose(s_fp);
    s_fp = NULL;
  }
  s_span_depth = 0;
}

/* ------------------------------------------------------------------ */
/* Event recording                                                     */
/* ------------------------------------------------------------------ */

/* ------------------------------------------------------------------ */
/* Event formatting                                                    */
/* ------------------------------------------------------------------ */

/* Hand-rolled formatting for the hot events. sprintf with %s/%lu/%.2f costs
 * thousands of cycles per call on a 400 MHz Celeron under Open Watcom, which
 * dominates the cost of recording an event; these write the same bytes
 * straight into s_fmt. Names longer than C89TRACE_NAME_MAX are truncated. */
#define C89TRACE_NAME_MAX 160

static char *c89trace_put_(char *p, const char *s) {
  while (*s)
    *p++ = *s++;
  return p;
}

static char *c89trace_put_name_(char *p, const char *s) {
  const char *end = s + C89TRACE_NAME_MAX;
  while (*s && s < end)
    *p++ = *s++;
  return p;
}

static char *c89trace_put_ulong_(char *p, unsigned long v) {
  char t[12];
  int n = 0;
  do {
    t[n++] = (char)('0' + (int)(v % 10UL));
    v /= 10UL;
  } while (v);
  while (n)
    *p++ = t[--n];
  return p;
}

/* "%.2f" for |v| < 4e7 (hundredths fit in an unsigned long); outside that
 * range, and for NaN, defers to sprintf. */
static char *c89trace_put_fixed2_(char *p, double v) {
  unsigned long h;
  if (!(v > -4.0e7 && v < 4.0e7))
    return p + sprintf(p, "%.2f", v);
  if (v < 0.0) {
    *p++ = '-';
    v = -v;
  }
  h = (unsigned long)(v * 100.0 + 0.5);
  p = c89trace_put_ulong_(p, h / 100UL);
  *p++ = '.';
  *p++ = (char)('0' + (int)((h % 100UL) / 10UL));
  *p++ = (char)('0' + (int)(h % 10UL));
  return p;
}

static void c89trace_emit_span_(const char *name, unsigned long ts) {
  char *p = s_fmt;
  p = c89trace_put_(p, "{\"ph\":\"B\",\"name\":\"");
  p = c89trace_put_name_(p, name);
  p = c89trace_put_(p, "\",\"ts\":");
  p = c89trace_put_ulong_(p, ts);
  p = c89trace_put_(p, ",\"pid\":1,\"tid\":1}");
  c89trace_emit_len_(s_fmt, (size_t)(p - s_fmt));
}

static void c89trace_emit_span_end_(unsigned long ts) {
  char *p = s_fmt;
  p = c89trace_put_(p, "{\"ph\":\"E\",\"ts\":");
  p = c89trace_put_ulong_(p, ts);
  p = c89trace_put_(p, ",\"pid\":1,\"tid\":1}");
  c89trace_emit_len_(s_fmt, (size_t)(p - s_fmt));
}


void c89trace_begin(const char *name) {
  unsigned long ts;
  if (!s_fp && !s_buf)
    return;
  if (s_max_span_depth >= 0 && s_span_depth >= s_max_span_depth) {
    s_span_depth++;
    return;
  }
  s_span_depth++;
  ts = (unsigned long)c89trace_now_us();
  c89trace_emit_span_(name, ts);
}

void c89trace_end(void) {
  unsigned long ts;
  if (!s_fp && !s_buf)
    return;
  if (s_span_depth > 0) {
    s_span_depth--;
    if (s_max_span_depth >= 0 && s_span_depth >= s_max_span_depth)
      return;
  } else if (s_max_span_depth >= 0) {
    return;
  }
  ts = (unsigned long)c89trace_now_us();
  c89trace_emit_span_end_(ts);
}

/* Same event shape as c89trace_begin/c89trace_end, but ignores
 * s_max_span_depth entirely and never touches s_span_depth. A curated
 * span emitted this way is unaffected by however deep its real call
 * site is, and does not change what the depth cap admits for ordinary
 * spans opened while it is on the stack. */
void c89trace_begin_shallow(const char *name) {
  unsigned long ts;
  if (!s_fp && !s_buf)
    return;
  ts = (unsigned long)c89trace_now_us();
  c89trace_emit_span_(name, ts);
}

void c89trace_end_shallow(void) {
  unsigned long ts;
  if (!s_fp && !s_buf)
    return;
  ts = (unsigned long)c89trace_now_us();
  c89trace_emit_span_end_(ts);
}

void c89trace_set_max_span_depth(int levels) {
  s_max_span_depth = levels < -1 ? -1 : levels;
}

void c89trace_counter(const char *name, double value) {
  unsigned long ts;
  if (!s_fp && !s_buf)
    return;
  ts = (unsigned long)c89trace_now_us();
  {
    char *p = s_fmt;
    p = c89trace_put_(p, "{\"ph\":\"C\",\"name\":\"");
    p = c89trace_put_name_(p, name);
    p = c89trace_put_(p, "\",\"ts\":");
    p = c89trace_put_ulong_(p, ts);
    p = c89trace_put_(p, ",\"pid\":1,\"tid\":1,\"args\":{\"");
    p = c89trace_put_name_(p, name);
    p = c89trace_put_(p, "\":");
    p = c89trace_put_fixed2_(p, value);
    p = c89trace_put_(p, "}}");
    c89trace_emit_len_(s_fmt, (size_t)(p - s_fmt));
  }
}

void c89trace_counter2(const char *name,
                    const char *key1, double val1,
                    const char *key2, double val2) {
  unsigned long ts;
  if (!s_fp && !s_buf)
    return;
  ts = (unsigned long)c89trace_now_us();
  {
    char *p = s_fmt;
    p = c89trace_put_(p, "{\"ph\":\"C\",\"name\":\"");
    p = c89trace_put_name_(p, name);
    p = c89trace_put_(p, "\",\"ts\":");
    p = c89trace_put_ulong_(p, ts);
    p = c89trace_put_(p, ",\"pid\":1,\"tid\":1,\"args\":{\"");
    p = c89trace_put_name_(p, key1);
    p = c89trace_put_(p, "\":");
    p = c89trace_put_fixed2_(p, val1);
    p = c89trace_put_(p, ",\"");
    p = c89trace_put_name_(p, key2);
    p = c89trace_put_(p, "\":");
    p = c89trace_put_fixed2_(p, val2);
    p = c89trace_put_(p, "}}");
    c89trace_emit_len_(s_fmt, (size_t)(p - s_fmt));
  }
}

void c89trace_set_process_name(const char *name) {
  if (!s_fp && !s_buf)
    return;
  /* metadata events have no timestamp */
  sprintf(s_fmt,
    "{\"ph\":\"M\",\"name\":\"process_name\",\"pid\":1,\"tid\":1,"
    "\"args\":{\"name\":\"%s\"}}",
    name);
  c89trace_emit_(s_fmt);
}

void c89trace_set_thread_name(const char *name) {
  if (!s_fp && !s_buf)
    return;
  /* metadata events have no timestamp */
  sprintf(s_fmt,
    "{\"ph\":\"M\",\"name\":\"thread_name\",\"pid\":1,\"tid\":1,"
    "\"args\":{\"name\":\"%s\"}}",
    name);
  c89trace_emit_(s_fmt);
}

int c89trace_is_active(void) {
  return s_fp != NULL || s_buf != NULL;
}

/* Deliberately does not gate c89trace_begin/end/counter/counter2 itself:
 * this library has callers (e.g. mw2's net_client.c) that trace on their
 * own enable flag, independent of per-frame render sampling, and gating
 * every emission here would silently suppress those too. Callers that want
 * their own emissions gated by this flag read it with c89trace_frame_
 * sampled() -- see brender_2/drivers/rage_win's per-file ATI_TRACE_*
 * macros for the motivating case. */
void c89trace_set_frame_sampled(int sampled) {
  s_frame_sampled = sampled ? 1 : 0;
}

int c89trace_frame_sampled(void) {
  return s_frame_sampled;
}

/*
 * test_trace.c — Unit tests for Chrome Trace Format profiler
 *
 * Build:
 *   make test
 */

#include "unity.h"
#include "c89trace.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <unistd.h>
#endif

/* Temp file path used by tests */
static char s_tmp_path[256];

/* Read entire file into a malloc'd string. Caller must free(). */
static char *read_file(const char *path) {
  FILE *f;
  long len;
  char *buf;
  f = fopen(path, "rb");
  if (!f) return NULL;
  fseek(f, 0, SEEK_END);
  len = ftell(f);
  fseek(f, 0, SEEK_SET);
  buf = (char *)malloc((size_t)len + 1);
  if (buf) {
    fread(buf, 1, (size_t)len, f);
    buf[len] = '\0';
  }
  fclose(f);
  return buf;
}

/* Count occurrences of needle in haystack. */
static int count_str(const char *haystack, const char *needle) {
  int count = 0;
  const char *p = haystack;
  size_t nlen = strlen(needle);
  while ((p = strstr(p, needle)) != NULL) {
    count++;
    p += nlen;
  }
  return count;
}

void setUp(void) {
  /* Generate a unique temp path per test */
#ifdef _WIN32
  sprintf(s_tmp_path, "trace_test_%d.json", (int)GetTickCount());
#else
  sprintf(s_tmp_path, "/tmp/trace_test_%d.json", (int)getpid());
#endif
}

void tearDown(void) {
  /* Clean up temp file */
  remove(s_tmp_path);
}

/* ------------------------------------------------------------------ */
/* Tests                                                               */
/* ------------------------------------------------------------------ */

void test_init_creates_file(void) {
  c89trace_init(s_tmp_path);
  TEST_ASSERT_TRUE(c89trace_is_active());
  c89trace_shutdown();
  TEST_ASSERT_FALSE(c89trace_is_active());

  /* File should exist and be valid JSON array */
  {
    char *data = read_file(s_tmp_path);
    TEST_ASSERT_NOT_NULL(data);
    TEST_ASSERT_EQUAL_CHAR('[', data[0]);
    TEST_ASSERT_NOT_NULL(strstr(data, "]"));
    free(data);
  }
}

void test_double_init_ignored(void) {
  c89trace_init(s_tmp_path);
  c89trace_init(s_tmp_path); /* should be a no-op */
  TEST_ASSERT_TRUE(c89trace_is_active());
  c89trace_shutdown();
  TEST_ASSERT_FALSE(c89trace_is_active());
}

void test_calls_when_inactive_are_safe(void) {
  /* None of these should crash when tracing is not active */
  c89trace_begin("test");
  c89trace_end();
  c89trace_counter("fps", 60.0);
  c89trace_counter2("timing", "a", 1.0, "b", 2.0);
  c89trace_set_process_name("test");
  c89trace_set_thread_name("test");
  c89trace_shutdown();
  TEST_ASSERT_FALSE(c89trace_is_active());
}

void test_begin_end_produces_b_e_events(void) {
  char *data;
  c89trace_init(s_tmp_path);
  c89trace_begin("outer");
  c89trace_begin("inner");
  c89trace_end();
  c89trace_end();
  c89trace_shutdown();

  data = read_file(s_tmp_path);
  TEST_ASSERT_NOT_NULL(data);

  /* Should have B and E events */
  TEST_ASSERT_EQUAL_INT(2, count_str(data, "\"ph\":\"B\""));
  TEST_ASSERT_EQUAL_INT(2, count_str(data, "\"ph\":\"E\""));

  /* Should have event names */
  TEST_ASSERT_NOT_NULL(strstr(data, "\"name\":\"outer\""));
  TEST_ASSERT_NOT_NULL(strstr(data, "\"name\":\"inner\""));

  /* Should have pid and tid */
  TEST_ASSERT_TRUE(count_str(data, "\"pid\":1") >= 4);
  TEST_ASSERT_TRUE(count_str(data, "\"tid\":1") >= 4);

  free(data);
}

void test_counter_produces_c_event(void) {
  char *data;
  c89trace_init(s_tmp_path);
  c89trace_counter("FPS", 59.5);
  c89trace_shutdown();

  data = read_file(s_tmp_path);
  TEST_ASSERT_NOT_NULL(data);

  TEST_ASSERT_EQUAL_INT(1, count_str(data, "\"name\":\"FPS\""));
  TEST_ASSERT_NOT_NULL(strstr(data, "59.50"));

  free(data);
}

void test_counter2_produces_two_args(void) {
  char *data;
  c89trace_init(s_tmp_path);
  c89trace_counter2("Frame Timing", "FPS", 30.0, "frame_ms", 33.3);
  c89trace_shutdown();

  data = read_file(s_tmp_path);
  TEST_ASSERT_NOT_NULL(data);

  TEST_ASSERT_NOT_NULL(strstr(data, "\"FPS\":30.00"));
  TEST_ASSERT_NOT_NULL(strstr(data, "\"frame_ms\":33.30"));

  free(data);
}

void test_metadata_events(void) {
  char *data;
  c89trace_init(s_tmp_path);
  c89trace_set_process_name("MyApp");
  c89trace_set_thread_name("MainThread");
  c89trace_shutdown();

  data = read_file(s_tmp_path);
  TEST_ASSERT_NOT_NULL(data);

  TEST_ASSERT_EQUAL_INT(2, count_str(data, "\"ph\":\"M\""));
  TEST_ASSERT_NOT_NULL(strstr(data, "\"process_name\""));
  TEST_ASSERT_NOT_NULL(strstr(data, "\"MyApp\""));
  TEST_ASSERT_NOT_NULL(strstr(data, "\"thread_name\""));
  TEST_ASSERT_NOT_NULL(strstr(data, "\"MainThread\""));

  free(data);
}

void test_timestamps_are_monotonic(void) {
  char *data;
  const char *p;
  double prev_ts, ts;
  int count;

  c89trace_init(s_tmp_path);
  c89trace_begin("a");
  c89trace_begin("b");
  c89trace_end();
  c89trace_begin("c");
  c89trace_end();
  c89trace_end();
  c89trace_shutdown();

  data = read_file(s_tmp_path);
  TEST_ASSERT_NOT_NULL(data);

  /* Extract all "ts": values and verify monotonic ordering */
  prev_ts = -1.0;
  count = 0;
  p = data;
  while ((p = strstr(p, "\"ts\":")) != NULL) {
    p += 5; /* skip "ts": */
    ts = atof(p);
    TEST_ASSERT_TRUE_MESSAGE(ts >= prev_ts, "Timestamps must be monotonically non-decreasing");
    prev_ts = ts;
    count++;
  }
  TEST_ASSERT_TRUE(count >= 6); /* 3 begin + 3 end */

  free(data);
}

void test_no_trailing_comma(void) {
  char *data;
  c89trace_init(s_tmp_path);
  c89trace_begin("x");
  c89trace_end();
  c89trace_shutdown();

  data = read_file(s_tmp_path);
  TEST_ASSERT_NOT_NULL(data);

  /* JSON must not have ",\n]" — that's invalid */
  TEST_ASSERT_NULL(strstr(data, ",\n]"));
  TEST_ASSERT_NULL(strstr(data, ",]"));

  /* Must start with [ and end with ] */
  TEST_ASSERT_EQUAL_CHAR('[', data[0]);
  TEST_ASSERT_NOT_NULL(strstr(data, "]\n"));

  free(data);
}

void test_empty_trace(void) {
  char *data;
  c89trace_init(s_tmp_path);
  c89trace_shutdown();

  data = read_file(s_tmp_path);
  TEST_ASSERT_NOT_NULL(data);

  /* Should be a valid empty JSON array */
  TEST_ASSERT_NOT_NULL(strstr(data, "[\n"));
  TEST_ASSERT_NOT_NULL(strstr(data, "]\n"));

  free(data);
}

void test_timer_microsecond_precision(void) {
  /* c89trace_now_us should return values in microseconds and advance */
  double t1, t2;
  volatile int i; /* prevent optimizer from eliding the loop */

  t1 = c89trace_now_us();
  /* Busy-wait a bit */
  for (i = 0; i < 100000; i++) {}
  t2 = c89trace_now_us();

  TEST_ASSERT_TRUE_MESSAGE(t2 > t1, "Timer must advance");
  TEST_ASSERT_TRUE_MESSAGE(t2 - t1 < 10000000.0, "Elapsed should be < 10 seconds");
}

void test_many_events_valid_json(void) {
  char *data;
  int i;

  c89trace_init(s_tmp_path);
  for (i = 0; i < 100; i++) {
    c89trace_begin("frame");
    c89trace_begin("work");
    c89trace_end();
    c89trace_end();
    c89trace_counter("FPS", 60.0);
  }
  c89trace_shutdown();

  data = read_file(s_tmp_path);
  TEST_ASSERT_NOT_NULL(data);

  /* 100 frames * (2 B + 2 E + 1 C) = 500 user events.
   * Self-instrumentation adds extra C events (trace_write_us) in
   * streaming mode, so count user counters by name instead. */
  TEST_ASSERT_EQUAL_INT(200, count_str(data, "\"ph\":\"B\""));
  TEST_ASSERT_EQUAL_INT(200, count_str(data, "\"ph\":\"E\""));
  TEST_ASSERT_EQUAL_INT(100, count_str(data, "\"name\":\"FPS\""));

  /* No trailing comma */
  TEST_ASSERT_NULL(strstr(data, ",\n]"));

  free(data);
}

void test_span_depth_limit_keeps_outer_spans_and_counters(void) {
  char *data;

  c89trace_set_max_span_depth(2);
  c89trace_init(s_tmp_path);
  c89trace_begin("frame");
  c89trace_begin("render");
  c89trace_begin("per_model");
  c89trace_counter("inside_suppressed_span", 7.0);
  c89trace_end();
  c89trace_end();
  c89trace_end();
  c89trace_begin("after_suppressed_span");
  c89trace_end();
  c89trace_shutdown();

  data = read_file(s_tmp_path);
  TEST_ASSERT_NOT_NULL(data);
  TEST_ASSERT_EQUAL_INT(3, count_str(data, "\"ph\":\"B\""));
  TEST_ASSERT_EQUAL_INT(3, count_str(data, "\"ph\":\"E\""));
  TEST_ASSERT_NOT_NULL(strstr(data, "\"name\":\"frame\""));
  TEST_ASSERT_NOT_NULL(strstr(data, "\"name\":\"render\""));
  TEST_ASSERT_NULL(strstr(data, "\"name\":\"per_model\""));
  TEST_ASSERT_NOT_NULL(strstr(data, "\"name\":\"inside_suppressed_span\""));
  TEST_ASSERT_NOT_NULL(strstr(data, "\"name\":\"after_suppressed_span\""));
  free(data);

  c89trace_set_max_span_depth(-1);
}

/* The hand-rolled "%.2f" must print what printf prints, including the sign,
 * zero, sub-unit and out-of-fast-path (large) values. */
void test_counter_values_match_printf(void) {
  static const double vals[] = { 0.0, 0.004, 0.12, 1.0, 7.0, 59.5, 99.99,
                                 1234.567, 100000.25, -0.5, -12.34,
                                 3.99999e6, 5.0e7, -5.0e7, 1.0e12 };
  char expect[64];
  char *data;
  unsigned i;
  c89trace_init(s_tmp_path);
  for (i = 0; i < sizeof(vals) / sizeof(vals[0]); i++)
    c89trace_counter("v", vals[i]);
  c89trace_shutdown();

  data = read_file(s_tmp_path);
  TEST_ASSERT_NOT_NULL(data);
  for (i = 0; i < sizeof(vals) / sizeof(vals[0]); i++) {
    sprintf(expect, "\"v\":%.2f}}", vals[i]);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(data, expect), expect);
  }
  free(data);
}

/* ------------------------------------------------------------------ */
/* Main                                                                */
/* ------------------------------------------------------------------ */

int main(void) {
  UNITY_BEGIN();

  RUN_TEST(test_init_creates_file);
  RUN_TEST(test_double_init_ignored);
  RUN_TEST(test_calls_when_inactive_are_safe);
  RUN_TEST(test_begin_end_produces_b_e_events);
  RUN_TEST(test_counter_produces_c_event);
  RUN_TEST(test_counter2_produces_two_args);
  RUN_TEST(test_metadata_events);
  RUN_TEST(test_timestamps_are_monotonic);
  RUN_TEST(test_no_trailing_comma);
  RUN_TEST(test_empty_trace);
  RUN_TEST(test_timer_microsecond_precision);
  RUN_TEST(test_many_events_valid_json);
  RUN_TEST(test_span_depth_limit_keeps_outer_spans_and_counters);
  RUN_TEST(test_counter_values_match_printf);

  return UNITY_END();
}

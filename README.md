# c89trace

Single-file C89 profiler that outputs [Chrome Trace Format](https://docs.google.com/document/d/1CvAClvFfyA5R-PhYUmn5OOQtYMH4h6I0nSsKchNAySU/preview) JSON. Open traces in [Perfetto](https://ui.perfetto.dev) or `chrome://tracing`.

- **Two files** — drop `c89trace.h` and `c89trace.c` into your project
- **Two modes** — streaming (real-time to disk) or buffered (zero I/O during recording)
- **Self-instrumented** — streaming mode emits `trace_write_us` counters so you can see filesystem flush stalls in the trace itself
- **Microsecond precision** — `QueryPerformanceCounter` on Windows, `clock_gettime` on POSIX
- **Compiles everywhere** — Open Watcom, MSVC 6, GCC, Clang, Borland, you name it

Built for profiling retro game engines on Windows 98 hardware. If your compiler predates the iPod, this will work.

## Usage

```c
#include "c89trace.h"

int main(void) {
  int i;
  c89trace_init("trace.json");
  c89trace_set_process_name("My App");

  for (i = 0; i < 1000; i++) {
    c89trace_begin("frame");
      c89trace_begin("update");
      /* ... */
      c89trace_end();
      c89trace_begin("render");
      /* ... */
      c89trace_end();
    c89trace_end();
    c89trace_counter("FPS", fps);
  }

  c89trace_shutdown();
  return 0;
}
```

Drag `trace.json` into [ui.perfetto.dev](https://ui.perfetto.dev). Done.

## API

| Function | Description |
|----------|-------------|
| `c89trace_init(path)` | Stream events to disk (real-time, may stall on FAT32) |
| `c89trace_init_buffered(path, size)` | Buffer events in RAM, write at shutdown (zero I/O during recording) |
| `c89trace_shutdown()` | Close/write trace file |
| `c89trace_begin(name)` | Start a duration span (nestable) |
| `c89trace_end()` | End the most recent span |
| `c89trace_counter(name, value)` | Record a counter (graphs in Perfetto) |
| `c89trace_counter2(name, k1, v1, k2, v2)` | Counter with two values |
| `c89trace_set_process_name(name)` | Label the process in the viewer |
| `c89trace_set_thread_name(name)` | Label the thread in the viewer |
| `c89trace_is_active()` | Returns 1 if tracing, 0 otherwise |
| `c89trace_now_us()` | Current timestamp in microseconds |

All functions are no-ops when tracing is inactive, so you can leave instrumentation in production code.

## Custom timer

Define `TRACE_CUSTOM_TIMER` at compile time and provide your own `c89trace_now_us()`:

```c
#define TRACE_CUSTOM_TIMER
#include "c89trace.h"

double c89trace_now_us(void) {
  /* your platform-specific timer here */
}
```

## Build & test

```sh
git clone --recursive https://github.com/dj0nes/c89trace.git
cd c89trace
make test
```

Tests use [Unity](https://github.com/ThrowTheSwitch/Unity) (included as a submodule).

## License

MIT

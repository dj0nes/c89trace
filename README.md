# c89trace

Single-file C89 profiler that outputs [Chrome Trace Format](https://docs.google.com/document/d/1CvAClvFfyA5R-PhYUmn5OOQtYMH4h6I0nSsKchNAySU/preview) JSON. Open traces in [Perfetto](https://ui.perfetto.dev) or `chrome://tracing`.

- **~150 lines of C89** — no C99, no C++, no dependencies beyond libc
- **Two files** — drop `c89trace.h` and `c89trace.c` into your project
- **Zero allocations** — streams JSON directly to `FILE*`
- **Microsecond precision** — `QueryPerformanceCounter` on Windows, `clock_gettime` on POSIX
- **Compiles everywhere** — Open Watcom, MSVC 6, GCC, Clang, Borland, you name it

Built for profiling retro game engines on Windows 98 hardware. If your compiler predates the iPod, this will work.

## Usage

```c
#include "c89trace.h"

int main(void) {
  int i;
  trace_init("trace.json");
  trace_set_process_name("My App");

  for (i = 0; i < 1000; i++) {
    trace_begin("frame");
      trace_begin("update");
      /* ... */
      trace_end();
      trace_begin("render");
      /* ... */
      trace_end();
    trace_end();
    trace_counter("FPS", fps);
  }

  trace_shutdown();
  return 0;
}
```

Drag `trace.json` into [ui.perfetto.dev](https://ui.perfetto.dev). Done.

## API

| Function | Description |
|----------|-------------|
| `trace_init(path)` | Open trace file |
| `trace_shutdown()` | Close trace file |
| `trace_begin(name)` | Start a duration span (nestable) |
| `trace_end()` | End the most recent span |
| `trace_counter(name, value)` | Record a counter (graphs in Perfetto) |
| `trace_counter2(name, k1, v1, k2, v2)` | Counter with two values |
| `trace_set_process_name(name)` | Label the process in the viewer |
| `trace_set_thread_name(name)` | Label the thread in the viewer |
| `trace_is_active()` | Returns 1 if tracing, 0 otherwise |
| `trace_now_us()` | Current timestamp in microseconds |

All functions are no-ops when tracing is inactive, so you can leave instrumentation in production code.

## Custom timer

Define `TRACE_CUSTOM_TIMER` at compile time and provide your own `trace_now_us()`:

```c
#define TRACE_CUSTOM_TIMER
#include "c89trace.h"

double trace_now_us(void) {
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

[//]: # (
Copyright Soramitsu Co., 2021-2023
Copyright Quadrivium Co., 2023
All Rights Reserved
SPDX-License-Identifier: Apache-2.0
)

# Soralog: High-Performance Logging Library

[Русская версия](README.ru.md)

## Overview

Soralog is a high-performance, flexible logging library designed for C++ applications. It provides robust logging features, supports multiple logging backends, and allows extensive customization. The library is designed to be lightweight, efficient, and easy to integrate into various projects.

## Features

- Multiple log sinks: console, file, syslog, Windows Event Log, and multisink.
- Event queue: a logging call puts its event without locks (the first call
  of a thread into a sink takes one); on 64-bit ARM every thread logging into
  a sink gets a ring of its own, up to 16.
- Thread-safe logging with minimal overhead.
- Hierarchical logging groups with inheritance.
- Configurable log levels and thread info (name or id) in the lines.
- Configurable via YAML or programmatically.
- Macro-based or object-based logging interface (up to user).
- Platforms: Linux, macOS, Windows (MSVC, MinGW), FreeBSD 14 and 15, OpenBSD 7.8,
  NetBSD 10 and DragonFly BSD 6.4; static or shared libraries.

## Why Soralog

### Performance

Measured against spdlog, quill, BqLog, fmtlog and Boost.Log under the same
load, with the same line layout (BqLog's is fixed) and nobody dropping events
([method](docs/benchmark/README.md),
[full results](docs/benchmark/results/apple-m4-max-macos-27.2/report.md);
Apple M4 Max):

- **Highest throughput from several threads.** From one thread Soralog
  writes 16.8 M events/s, about 1.5× quill and 3.8–4.8× spdlog; only BqLog
  writes more, 18.6 M, its call only copying the arguments for its worker
  to format. From 4 threads Soralog writes 29 M, where BqLog does 21.3 M,
  quill 11.4 M, fmtlog 6.7 M, spdlog 1.3–1.9 M and Boost.Log 0.9 M; with
  1000-byte messages 8.2 M against 3.9 M for BqLog.
- **Cheap logging calls.** At a steady 100,000 events/s a call takes 0.04 µs
  at the median and stays under 0.3 µs at p99.9 from one thread and 0.6 µs
  from four; BqLog has tails of 1.5–3.3 µs, spdlog and Boost.Log of 7–19 µs.
- **Little CPU in the background.** At 100,000 events/s the worker takes
  under 1% of a core, as BqLog's does, against 2–3% for the threads of quill
  and fmtlog and 24–31% for spdlog's async worker and Boost.Log's feeding
  thread; at 1,000,000 events/s it takes 12%, against 6% for BqLog, 15% for
  fmtlog, 34% for quill, 63% for spdlog and 82% for Boost.Log.
- **Freshness is a setting.** How fresh the file is depends on `latency`:
  with 1–10 ms lines reach the file within ~1.6–13 ms, and calls cost the
  same ([how settings affect
  performance](docs/benchmark/soralog-settings.md)).
- **Bounded memory.** The event queue of a file sink takes 2.25 MiB by
  default (2.5 MiB with Apple clang), allocated with the sink. On 64-bit ARM that is one ring for each
  thread logging into the sink: a ring is added when a new thread logs into
  it for the first time, up to 16 rings (36 MiB, or 40 with Apple clang), and later threads share
  them. Elsewhere the queue is one ring and never grows. When a ring is
  full, the writer waits for room, so no event is lost.

### Convenience

- **Hierarchical groups.** Loggers belong to groups, and groups form a tree:
  a group takes its level and sink from its parent unless it sets its own.
  Changing a group's level or sink at runtime applies to every group and
  logger below it that does not override it.
- **Configuration as data.** A YAML file, or several applied in order,
  describes sinks and groups. The same can be done in code, and both ways
  can be combined.
- **Sinks for the usual destinations.** They cover console (optionally
  colored), file (reopened on request, for external log rotation), syslog,
  Windows Event Log, and multisinks fanning out to several of them. Each
  sink has its own level and buffering.
- **Details that save time.** Lines can carry thread names or ids and the
  place of the logging call, and messages use `fmt`-style formatting; a
  macro checks a literal format against its arguments when the code
  compiles. A sink reacts to a failing disk as configured: it waits, ignores
  or terminates the process. Trace and debug macros can be compiled out
  entirely (`WITHOUT_TRACE_LOG_LEVEL`, `WITHOUT_DEBUG_LOG_LEVEL`).

### When to choose it

Soralog fits best where an application logs a lot from a few threads and
must not slow down for it: servers, network nodes, processing pipelines,
anything where logging sits on the hot path. There its throughput is
higher and its background load lower than those of spdlog, quill, fmtlog
and Boost.Log, and the levels and sinks of its groups can be changed while
it runs.

Look at the alternatives in four cases.

1. **Many threads log at saturation, and the tail of a call matters more
   than throughput.** With 4 threads quill's calls stay at ~0.2 µs at
   p99.9, while Soralog's reach ~2 µs, and with 8 threads 1.6 µs against
   10 µs, though Soralog writes 2.3–2.6× more events meanwhile (29.2 M and
   24.4 M events/s against 11.4 M and 10.6 M).
2. **Lines must reach the file within a millisecond without any tuning.**
   spdlog's small stdio buffer delivers them in ~0.5 ms at 100,000 events/s,
   paid for with microsecond tails in the calls. Soralog needs `latency: 1`
   for about that: ~0.6–0.8 ms at the median, 1.2–1.6 ms at p99.
3. **A custom line layout or ready-made sinks for every case are needed**,
   such as rotation by size or date or network output: spdlog has more of
   them.
4. **One thread logs at saturation on Apple silicon.** BqLog writes 11%
   more there (18.6 M events/s against 16.8 M) and its worker takes 6% of a
   core at 1,000,000 events/s against 12%, for a fixed line layout with
   millisecond time, lines held ~7 ms in its write cache at 100,000
   events/s even with a latency of 1 ms, and call tails of 1.5–3.3 µs. On
   the AMD Ryzen Soralog is ahead there too (9.3 M against 7.2 M).

## Performance

Typical numbers for a file sink with default settings (event buffer of 2048
events, message length limit 1024 bytes, write buffer 4 MB, latency 1000 ms),
64-byte messages, 112-byte lines, logged through `Logger`. Release build,
Apple M4 Max (12 performance + 4 efficiency cores), macOS 27.2.1, APFS on the
internal SSD, Homebrew clang 23. Median of 3 runs of 1,000,000 events each.

| Writer threads | Throughput, events/s | `push` p50 | `push` p99 | `push` p99.9 |
|---:|---:|---:|---:|---:|
| 1 | 16.8 M | < 0.05 µs | 0.09 µs | 0.17 µs |
| 2 | 20.9 M (20.8–23.0 M) | < 0.05 µs | 0.13 µs | 0.17 µs |
| 4 | 29.2 M | 0.08 µs | 0.21 µs | 2.0 µs |
| 8 | 24.4 M | 0.13 µs | 4.9 µs | 9.7 µs |

Throughput here is the saturation point. Writers log as fast as they can:
one writer is limited by its own formatting, more writers by the sink worker
writing the file, and past that point writers wait for room in the queue.

At a steady 100,000 events/s the worker takes under 1% of a core, and
`push` stays at p99.9 below 0.3 µs with 1 thread or 0.6 µs with 4. Events
reach the file within 20 ms: at this load the worker is woken by the
buffer filling up, before the latency timer fires.

Numbers depend on the machine, the file system and the settings; on Apple
silicon the clock ticks every 41.7 ns, so the shortest times are rounded to
it. To measure on your hardware build with `-DBUILD_BENCHMARKS=ON` and run
`soralog_benchmark --scenario load --sink-path <file>`; see its `--help` for
the load and sink parameters. The method, the comparison with other loggers,
its results and how the settings affect performance are in
[docs/benchmark](docs/benchmark/README.md).

## Installation

### Dependencies

Soralog requires a C++20 compiler and:
- `fmt` 8 or newer for formatting log messages.
- `yaml-cpp` for convenient configuring.
- `gtest` for unit tests (optional).

Soralog uses CMake as its build system and supports different configurations through CMake options.

### Build Options

- `BUILD_TESTS` (default: `OFF`) – Build unit tests.
- `EXAMPLES` (default: `OFF`) – Build example programs; enable with `-DEXAMPLES=ON`.
- `BUILD_SHARED_LIBS` (default: `OFF`) – Build shared libraries instead of static ones; on Windows the DLLs export all their functions.
- `SYSLOG_SINK` (default: `ON`, `OFF` on Windows) – Build the syslog sink; not available on Windows.
- `EVENTLOG_SINK` (default: `ON` on Windows, `OFF` elsewhere) – Build the Windows Event Log sink; available on Windows only.
- `BUILD_BENCHMARKS` (default: `OFF`) – Build the benchmark of the event buffer and sinks.
- `BUILD_BENCHMARK_COMPARE` (default: `OFF`) – Build the comparison with other loggers (spdlog, quill, BqLog, fmtlog, Boost.Log); needs vcpkg, implies `BUILD_BENCHMARKS`.
- `SORALOG_FMT_HEADER_ONLY` (default: `OFF`) – Use the header-only fmt (`fmt::fmt-header-only`) instead of the compiled library, see below.
- `ASAN`, `LSAN`, `MSAN`, `TSAN`, `UBSAN` (default: `OFF`) – Enable a sanitizer; set one at a time: of several, only the first in this list takes effect.

The preprocessor macro `SORALOG_RING_PER_THREAD` (default: `1` on 64-bit ARM,
`0` elsewhere) selects the event queue of the sinks: a ring per thread
logging into a sink, or one ring shared by all of them. It is not a CMake
option, and it changes the layout of `Sink`: the library and every program
that includes its headers must be built with the same value, for example
`-DCMAKE_CXX_FLAGS=-DSORALOG_RING_PER_THREAD=0` for both.

With `SORALOG_FMT_HEADER_ONLY` the libraries link `fmt::fmt-header-only`,
which passes `FMT_HEADER_ONLY` to every target linked with them. fmt is then
compiled into each of them and into each shared library, and every file
that includes the soralog headers takes longer to build. The header-only fmt
is also used when fmt has no compiled target, as with Conan's
`fmt/*:header_only`. A program must not mix the two: code that uses fmt
itself links the target soralog is built with, which `find_package(soralog)`
gives as `SORALOG_FMT_TARGET`.

The header-only fmt makes logging no faster. On an Apple M4 Max with clang 23
and on an AMD Ryzen 7 5800H with g++ 13 the throughput and the latencies of
the comparison suite stayed within the spread of its runs, and with g++ a
call through `SL_INFO` with three arguments took 6% longer in one thread.
Each file that includes the soralog headers compiled about 0.45 s longer
with clang. The option is there for packages that provide the header-only
fmt only.

### Supported Package Managers

Soralog is available as the package `soralog` in Hunter, vcpkg, xmake and Conan.

When built from source, Soralog takes its dependencies via `hunter` or `vcpkg`, or uses those already installed (`PACKAGE_MANAGER=none`). By default, `hunter` is used unless a `vcpkg` toolchain file is detected.

```sh
git clone https://github.com/xDimon/soralog.git
cd soralog
mkdir build && cd build
cmake .. -DBUILD_TESTS=ON -DEXAMPLES=ON
make
```

To use `vcpkg`, specify the toolchain file:

```sh
cmake -DCMAKE_TOOLCHAIN_FILE=/path/to/vcpkg.cmake ..
```

To build without a package manager, set `PACKAGE_MANAGER=none`; `fmt` and `yaml-cpp` (and `GTest` for tests) must then be found by `find_package` in config mode, e.g. through `CMAKE_PREFIX_PATH`:

```sh
cmake -DPACKAGE_MANAGER=none -DCMAKE_PREFIX_PATH=/path/to/deps ..
```

To include Soralog in your project, add the following to your CMakeLists.txt:

```cmake
find_package(soralog REQUIRED)
target_link_libraries(your_project PRIVATE soralog::soralog)
```

`soralog::soralog` is the core; `ConfiguratorFromYAML` is in `soralog::yaml`,
`FallbackConfigurator` in `soralog::fallback` and `simpleLogger()` in
`soralog::simple`: link the ones you use.

## Basic Usage

### The Quickest Start

```cpp
#include <soralog/macro.hpp>
#include <soralog/simple_logger.hpp>

auto logger = soralog::simpleLogger();  // "main", INFO, to stdout
SL_INFO(logger, "Hello, {}!", "world");
```

`simpleLogger(name, level, target)` needs no configuration; link
`soralog::simple`. The target is `"stdout"`, `"stderr"` or the path of a
file. Lines carry the place of a call made by a macro, and the console gets
colors where they are seen. A name gives the same logger while it is in use,
with the level and target of the first call. These loggers live in a logging
system of their own, created on the first call and never destroyed, so that
destructors of static objects can still log; its sinks are flushed at exit,
and a line logged after that, by a destructor of a static object created
before the first call or by a thread still running, may be lost. The flush
is registered in the module that calls `simpleLogger()`; on Windows call it
from the executable, not from a DLL, whose handlers run after the threads of
the sinks are gone. For groups,
several sinks or a configuration in YAML, set up a `LoggingSystem` as below.

### Creating a Logger

Before using any loggers, you must configure the logging system. The `LoggingSystem::configure()` method must be called, returning a `Configurator::Result` indicating success or failure.

```cpp
LoggingSystem logging_system(configurator); // See examples
const auto result = logging_system.configure();
if (result.has_error) {
  std::cerr << result.message;
}
auto logger = logging_system.getLogger("logger", "main_group");  // std::shared_ptr<soralog::Logger>
```

### Using logger methods

```cpp
logger->debug("Hello, {}!", "world");
logger->info("Hello, {}!", "world");
```

### Using Logging Macros

```cpp
SL_INFO(logger, "Hello, {}!", "world");
SL_WARN(logger, "Hello, {}!", "world");
```

A format written as a string literal is checked against the arguments at
compile time, as `fmt::format()` checks its format: a wrong placeholder, a
missing argument or an unclosed brace fails the build. A format kept in a
variable or built at run time is not checked: an error in it shows up in the
logged line, `Format error: ...`, at the ERROR level. The logger methods do not
check their format either. Define `SORALOG_NO_FORMAT_CHECK` to turn the check
off, e.g. while moving code with such errors to a new version. The check needs
the types of the arguments to have a `formatter` whose `parse()` is
`constexpr`, as `fmt::format()` needs.

### Rate-limited logging

A line in a hot place repeats thousands of times a second when something goes
wrong. These macros keep a few of such lines and count the rest:

```cpp
using namespace std::chrono_literals;
SL_WARN_LIMIT(logger, 1s, "peer {} timed out", id);    // once a second
SL_DEBUG_EVERY_N(logger, 1000, "batch {} done", n);    // calls 1, 1001, ...
SL_INFO_ONCE(logger, "no config, using defaults");     // the first call
```

`_LIMIT` logs at most once per interval, a `std::chrono::duration`; the calls
in between are not logged but counted, and the next line that goes says how
many: `peer 7 timed out (+4211 suppressed)`. `_EVERY_N` logs the 1st,
(N+1)-th, (2N+1)-th call, `_ONCE` the first one. The count is one per call
site for all the threads: 16 threads on one line still give one line a
second. The counts add up to all the calls suppressed; with threads calling
at once, a call that comes while a line is being taken may be counted in it
rather than in the next one. The level is checked first: a call at a level the logger drops does
not count. There are such macros for every level but `FATAL`, whose first
logged call aborts the process, and `SL_LOG_LIMIT(logger, level, interval, ...)`,
`SL_LOG_EVERY_N(logger, level, n, ...)`, `SL_LOG_ONCE(logger, level, ...)`
with the level as an argument.

### Assertions

`SL_ASSERT` checks a condition in every build, not only in debug ones like
`assert`, and logs it when it is false:

```cpp
SL_ASSERT(logger, ERROR, not queue.empty());
SL_ASSERT(logger, WARN, size <= limit, "size {} of {}", size, limit);
```

The arguments go in the order of `SL_LOG`: the logger, the level, then what
is logged. The level is a bare name: `TRACE`, `DEBUG`, `VERBOSE`, `INFO`,
`WARN`, `ERROR`, `CRITICAL` or `FATAL`; `soralog::Level::ERROR` does not
compile there, and `ERROR` works after `<windows.h>` too. A false condition
logs `Assertion failed: not queue.empty() (main.cpp:42)` at that level,
followed by `: <message>` if a message is given. The condition is evaluated
once, whatever the level of the logger; the message is formatted only when
the condition is false, and a literal format of it is checked at compile
time. At `FATAL` the process is aborted after the line, even if the logger is
turned off: a false condition there means the program cannot go on. A
condition with a comma outside parentheses goes in parentheses, as with
`assert`.

On Windows `<windows.h>` defines macros `ERROR` and `IGNORE`. Soralog headers
and macros work with either include order, but `Level::ERROR`,
`Level::IGNORE` and `AtFaultReactionType::IGNORE` written in your own code
after `<windows.h>` don't compile: include `<windows.h>` after them or
`#undef ERROR` and `#undef IGNORE`.

## Configuration model

Soralog supports passing multiple configurators to the `LoggingSystem`. These configurators are applied sequentially, allowing flexible and incremental configuration.

The configuration process occurs in four waves:

1. **Prepare** – initial setup and validation.
2. **Apply sinks** – creation and configuration of sinks.
3. **Apply groups** – setup of logging groups with hierarchy.
4. **Cleanup** – finalization and resource management.

Later configurators may override or extend settings from earlier ones, enabling complex configurations via cascading.

## Configuration File

Soralog uses a YAML-based configuration file. Below is a detailed breakdown of all available parameters.

### Notes

- The builtin sink `"*"` always exists and discards all output.
- The `syslog` sink is process-global; only one sink of `type: syslog` may be defined.
- The `latency` parameter controls flushing delay in milliseconds. Setting `latency: 0` makes every log call write its event out before returning, which may increase overhead.

### Example YAML Configuration

```yaml
sinks:
  - name: colored_stdout
    type: console
    stream: stdout
    color: true

  - name: file
    type: file
    path: /tmp/soralog.log

groups:
  - name: main
    sink: colored_stdout
    level: trace
    is_fallback: true
    children:
      - name: example_group
```

### Sink Configuration Options

#### Common Sink Parameters

Every sink type takes these, except `multisink`, which takes only `name`,
`type`, `level` and `sinks`.

| Parameter        | Type    | Required | Default    | Description                                                                                                 |
|------------------|---------|----------|------------|-------------------------------------------------------------------------------------------------------------|
| `name`           | string  | Yes      | N/A        | Unique identifier of the sink                                                                               |
| `type`           | string  | Yes      | N/A        | Sink type (`console`, `file`, `syslog`, `eventlog`, `multisink`)                                            |
| `thread`         | string  | No       | `none`     | Thread info mode (`name`, `id`, `none`)                                                                     |
| `source_location` | bool  | No       | `false`    | Write the place of the logging call, see below                                                              |
| `capacity`       | int     | No       | `64` / `2048`           | Number of events a ring of the event queue holds (console / file, syslog and eventlog); on 64-bit ARM every thread logging into the sink has a ring of its own, up to 16 |
| `max_message_length` | int | No       | `1024`                  | Max length of a log message in bytes, at least 64                                              |
| `buffer`         | int     | No       | `131072` / `4194304`    | Size of the write buffer in bytes (console / file, syslog and eventlog); the file sink splits it in two halves, see below |
| `latency`        | int     | No       | `200` / `1000`          | Max delay in milliseconds before flushing (console / file, syslog and eventlog). `0` means synchronous flush on every log event (higher overhead). |
| `level`          | string  | No       | `trace`    | Minimum log level (`trace`, `debug`, `verbose`, `info`, `warn`, `error`, `critical`, `off`)                         |

Events are written out by a worker thread. Besides requests (`flush()`, rotation, a `critical` line, a full queue), it wakes up for one of three reasons, whichever comes first:

- `latency` milliseconds have passed since the previous write. With small values the real period is longer than the setting: about 1.05–1.25× at 10 ms and 1.2–1.3× at 1 ms;
- the queue holds about 80% of `capacity` events. With a ring per thread this is estimated as the fill of the ring of the logging thread times the number of rings, so it is 80% of one ring, not of all of them;
- events keep coming fast: the file sink, while they come at 200,000 a second or more, and the console sink, while new ones arrive during a write, let them gather for about 100 µs and write them in larger pieces.

With `latency: 0` every log call writes its event out before returning.

With `source_location: true` a line carries the place of the logging call,
`main.cpp:42`, between the logger name and the message; a file name longer
than 32 characters is cut. The macros (`SL_INFO()` and the others) give the
place, the logger methods (`logger->info()`) do not: their lines have none;
`SL_ASSERT()` puts the place into its message instead. The place costs the
call three stores: the macro keeps the file and the line in static storage,
the event copies the line and the name of the file, a pointer and a size,
and the sink writes them out. So the name must still be there when the sink
writes: a shared library that logs with the macros must not be unloaded
before the sinks with `source_location: true` are flushed.

#### Console Sink (`type: console`)

| Parameter | Type   | Required | Default  | Description                         |
|-----------|--------|----------|----------|-------------------------------------|
| `stream`  | string | No       | `stdout` | Output stream (`stdout`, `stderr`)  |
| `color`   | bool or `auto` | No | `false`  | Colored output: `true` always, `false` never, `auto` where it is seen |

With `color: auto` the sink writes colors if its stream goes to a terminal
and the `NO_COLOR` environment variable is not set or empty
(<https://no-color.org>): a pipe or a file gets plain text. It is decided
once, when the sink is created. In code, the same is `std::nullopt` for the
`with_color` parameter of `SinkToConsole`.

On Windows a colored sink switches the console to the virtual terminal mode;
if the console doesn't support it, the output goes without colors.

#### File Sink (`type: file`)

| Parameter  | Type   | Required | Default | Description                                       |
|------------|--------|----------|---------|---------------------------------------------------|
| `path`     | string | Yes      | N/A     | Path to the log file, UTF-8                       |
| `at_fault` | string | No       | `wait`  | Action on failure (`terminate`, `wait`, `ignore`) |

With a nonzero `latency` the file is written by a thread of its own, named
`log:io:<sink name>` (cut to 15 characters; unnamed on Windows): the worker formats events into one half of `buffer`
while that thread writes the other half out, so a slow write does not stop
the queue from being drained. One write call writes at most one half. Each
half holds at least one line with a message of `max_message_length`, so with
a small `buffer` the two halves together may take more than `buffer`.

#### Syslog Sink (`type: syslog`)

| Parameter | Type   | Required | Default | Description                    |
|-----------|--------|----------|---------|--------------------------------|
| `ident`   | string | Yes      | N/A     | Identifier for syslog messages |

#### Event Log Sink (`type: eventlog`, Windows)

| Parameter  | Type    | Required | Default | Description                                  |
|------------|---------|----------|---------|----------------------------------------------|
| `source`   | string  | Yes      | N/A     | Event source name, as Event Viewer shows it  |
| `event_id` | integer | No       | `0`     | Event ID of the records, 0 to 65535          |

Records go to the Application log: fatal, critical and error as errors,
warnings as warnings, info, verbose and debug as information; trace is not
logged. The sink registers nothing, so Event Viewer prefixes the text with a
note that the description of the event ID is not found. To drop the note, the
installer of the application registers the source with a message file whose
message of that event ID is `%1`.

#### Multisink (`type: multisink`)

| Parameter | Type  | Required | Default | Description                           |
|-----------|-------|----------|---------|---------------------------------------|
| `sinks`   | array | Yes      | N/A     | List of sink names to forward logs to |

### Group Configuration Options

| Parameter     | Type   | Required              | Default | Description                                                                          |
|---------------|--------|-----------------------|---------|--------------------------------------------------------------------------------------|
| `name`        | string | Yes                   | N/A     | Unique identifier of the group                                                       |
| `sink`        | string | No                    | the parent's | Sink used for this group; a root group without one gets `*`, which drops the lines (with a warning) |
| `level`       | string | Yes (for root groups) | N/A     | Minimum log level (`trace`, `debug`, `verbose`, `info`, `warn`, `error`, `critical`, `off`) |
| `is_fallback` | bool   | No                    | `false` | Marks this group as the fallback: loggers whose group is not found go there; of several marked, the last one wins |
| `children`    | array  | No                    | `[]`    | List of child groups                                                                 |

## Writing a Sink

A sink derives from `soralog::Sink` and implements `flush()`,
`async_flush()`, `sync_flush()` and `rotate()`; it may override `drain()`,
the last resort of a writer finding the queue full. Its consumer takes
events with the protected `take_event(limit)`, one thread at a time, until
the call returns nothing. An event taken is valid until the next call, not
as long as the returned reference is kept: with a ring per thread the
reference does not hold the slot, unlike in v0.4.1. The call that finds the
limit exhausted frees the slots of the events taken.

## FATAL / CRITICAL Semantics

- **CRITICAL** log level causes the current sink to flush immediately.
- **FATAL** log level flushes all sinks and then aborts the process, unless
  the logger is turned off (level `off`); `SL_ASSERT()` at `FATAL` aborts
  even then.

## Examples

Soralog provides various examples demonstrating different use cases and configurations. Below is a list of available examples:

1. **01-simple_logger** – A logger in one call, without configuration: `simpleLogger()`.
2. **02-hello_world** – A minimal logging system configured by an inline YAML document, writing a simple message.
3. **03-manual** – Demonstrates programmatic configuration of logging without using a YAML config file.
4. **04-with_config_file** – Shows how to configure Soralog using a YAML configuration file, and the place of a call in the lines.
5. **05-multi_config** – Chains configurators: a later one overrides settings of a group declared by an earlier one.
6. **06-two_sinks** – Logging to two console sinks, stdout and stderr.
7. **07-multisink** – Uses a multisink to send log messages to multiple destinations.
8. **08-multisink_with_different_level** – Extends the multisink example by setting different log levels for different sinks.
9. **09-logfile** – Logging to file with buffering and latency control.
10. **10-logfile_rotate** – Reopening a log file renamed by external rotation (e.g. `logrotate`): `callRotateForAllSinks()`.
11. **11-macros** – Macros beyond plain logging: `SL_ASSERT` and the rate-limited macros (`_LIMIT`, `_EVERY_N`, `_ONCE`).
12. **99-most_features** – A comprehensive example showcasing most of Soralog’s features, including:
    - multi configurators (chosen in `main.cpp`)
    - multisinks
    - per-sink log levels
    - thread naming and concurrent logging
    - long message truncation

### Example Source Code

The source code for these examples is available in the [example](https://github.com/xDimon/soralog/tree/master/example) directory.

## Projects Using Soralog

Soralog is utilized in several open-source projects, including:

- [cpp-libp2p](https://github.com/libp2p/cpp-libp2p)
- [qlean-mini](https://github.com/qdrvm/qlean-mini)
- [Kagome](https://github.com/qdrvm/kagome)
- [cpp-jam](https://github.com/qdrvm/cpp-jam)

## Contributing

We welcome contributions! Feel free to submit issues and pull requests.

## License

Soralog is licensed under the Apache-2.0 license. See the LICENSE file for details.

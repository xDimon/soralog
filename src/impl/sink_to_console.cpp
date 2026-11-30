/**
 * Copyright Soramitsu Co., 2021-2023
 * Copyright Quadrivium Co., 2023
 * All Rights Reserved
 * SPDX-License-Identifier: Apache-2.0
 */

#include <soralog/impl/sink_to_console.hpp>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <string_view>
#include <thread>
#include <utility>

#include <fmt/color.h>
#include <fmt/format.h>

#include <soralog/internals.hpp>

#ifndef _WIN32
#include <unistd.h>
#endif

#ifdef _WIN32
// After soralog headers: windows.h defines macros named like Level values
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <io.h>
#include <windows.h>
#undef ERROR
#undef IGNORE
#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#endif
#endif

namespace soralog {

  namespace {

    // Separator used between logical parts of a log record.
    // A double space is chosen to distinguish from a single space.
    constexpr std::string_view separator = "  ";

    // Escape sequence to reset terminal text formatting to default.
    constexpr std::string_view reset_color = "\x1b[0m";

    // Bytes the escape sequences of the colors add to a line: a foreground
    // color (of the time, of the level) takes at most 19, as
    // "\x1b[38;2;255;255;255m", an emphasis (of the level, the name, the
    // text) or a reset 4; a line has two colors, three emphases and four
    // resets
    constexpr size_t kMaxColorBytes = 2 * 19 + 3 * 4 + 4 * 4;

    // How long the worker lets events gather in the queue while they keep
    // coming: one write per this time instead of one per a few events. Far
    // below the least nonzero latency, and never past its deadline
    constexpr auto kBatchWait = std::chrono::microseconds(100);

    // Mapping log levels to corresponding terminal colors.
    constexpr std::array<fmt::color, static_cast<size_t>(Level::TRACE) + 1>
        level_to_color_map{
            fmt::color::brown,         // OFF
            fmt::color::red,           // FATAL
            fmt::color::red,           // CRITICAL
            fmt::color::orange_red,    // ERROR
            fmt::color::orange,        // WARNING
            fmt::color::forest_green,  // INFO
            fmt::color::dark_green,    // VERBOSE
            fmt::color::medium_blue,   // DEBUG
            fmt::color::gray,          // TRACE
        };

    // Helper function to process multiple arguments.
    template <typename... Args>
    inline void pass(const Args...) {}

    // Dummy enum to use in template specialization.
    enum class V {};

    /**
     * @brief Applies a text style to the log message.
     *
     * Copies the style bytes into the character buffer and advances the
     * pointer.
     */
    template <typename T>
    V put_style(char *&ptr, T style) {
      auto size = std::end(style) - std::begin(style);
      std::memcpy(ptr, std::begin(style), size);
      // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
      ptr += size;
      return {};
    }

    /**
     * @brief Applies multiple text styles (in no particular order).
     */
    template <typename... Args>
    void put_style(char *&ptr, Args &&...styles) {
      pass(put_style(ptr, std::forward<Args>(styles))...);
    };

    /**
     * @brief Resets the text style to default using an ANSI escape sequence.
     */
    void put_reset_style(char *&ptr) {
      const auto &style = reset_color;
      auto size = style.size();
      std::memcpy(ptr, style.data(), size);
      // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
      ptr = ptr + size;
    }

    /**
     * @brief Sets the text style for a log level.
     *
     * Every level is bold, in a color of its own.
     */
    void put_level_style(char *&ptr, Level level) {
      assert(level <= Level::TRACE);
      // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-constant-array-index)
      auto color = level_to_color_map[static_cast<size_t>(level)];
      put_style(ptr,
                fmt::detail::make_foreground_color<char>(color),
                fmt::detail::make_emphasis<char>(fmt::emphasis::bold));
    }

    /**
     * @brief Applies formatting to the logger name.
     *
     * Logger names are displayed in bold for better visibility.
     */
    void put_name_style(char *&ptr) {
      put_style(ptr, fmt::detail::make_emphasis<char>(fmt::emphasis::bold));
    }

    /**
     * @brief Applies different text styles depending on the log level.
     *
     * - Critical and error messages are bold.
     * - Debug and trace messages are italicized.
     */
    void put_text_style(char *&ptr, Level level) {
      assert(level <= Level::TRACE);
      if (level <= Level::ERROR) {
        put_style(ptr, fmt::detail::make_emphasis<char>(fmt::emphasis::bold));
      } else if (level >= Level::DEBUG) {
        put_style(ptr, fmt::detail::make_emphasis<char>(fmt::emphasis::italic));
      }
    }

    /**
     * @brief Inserts a separator between log record fields.
     */
    void put_separator(char *&ptr) {
      for (auto c : separator) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
        *ptr++ = c;
      }
    }

    /**
     * @brief Writes a dot and the microseconds as six digits, zero-padded.
     * @param ptr Reference to the pointer where the digits should be written.
     * @param usec Microseconds, below 1000000.
     */
    void put_microseconds(char *&ptr, uint32_t usec) {
      // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
      *ptr++ = '.';
      for (int i = 5; i >= 0; --i) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
        ptr[i] = static_cast<char>('0' + (usec % 10));
        usec /= 10;
      }
      // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
      ptr += 6;
    }

    /**
     * @brief Writes the full string representation of a log level.
     *
     * Ensures that the level is padded to a fixed width of 8 characters.
     */
    void put_level(char *&ptr, Level level) {
      // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
      const char *const end = ptr + 8;
      const char *str = levelToStr(level);
      // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
      while (auto c = *str++) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
        *ptr++ = c;  // Copy characters one by one.
      }
      while (ptr < end) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
        *ptr++ = ' ';  // Pad with spaces to maintain alignment.
      }
    }

    /**
     * @brief Writes a single-character representation of a log level.
     */
    void put_level_short(char *&ptr, Level level) {
      // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
      *ptr++ = levelToChar(level);
    }

    /**
     * @brief Copies a string into the buffer without width constraints.
     */
    template <typename T>
    void put_string(char *&ptr, const T &name) {
      for (auto c : name) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
        *ptr++ = c;
      }
    }

    /**
     * @brief Copies a string into the buffer, ensuring a fixed width.
     *
     * If the string is shorter than the given width, it is padded with spaces.
     */
    template <typename T>
    void put_string(char *&ptr, const T &name, size_t width) {
      if (width == 0) {
        return;
      }
      for (auto c : name) {
        if (c == '\0' or width == 0) {
          break;
        }
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
        *ptr++ = c;
        --width;
      }
      while (width--) {
        *ptr++ = ' ';  // NOLINT  Pad remaining space with spaces.
      }
    }

    // The stream goes to a terminal
    bool isTerminal(SinkToConsole::Stream stream_type) {
      auto *file =
          stream_type == SinkToConsole::Stream::STDERR ? stderr : stdout;
#ifdef _WIN32
      return _isatty(_fileno(file)) != 0;
#else
      return isatty(fileno(file)) != 0;
#endif
    }

    /**
     * @brief Makes the console show ANSI escape sequences as colors.
     *
     * Windows console prints them as text unless switched to the virtual
     * terminal mode; the mode belongs to the console and stays switched.
     * @param stream_type Output stream of the sink.
     * @return False if the stream is a console that can't show colors.
     * Output redirected to a file or a pipe gets the sequences, as on POSIX.
     */
    bool enableColors([[maybe_unused]] SinkToConsole::Stream stream_type) {
#ifdef _WIN32
      HANDLE handle = GetStdHandle(stream_type == SinkToConsole::Stream::STDERR
                                       ? STD_ERROR_HANDLE
                                       : STD_OUTPUT_HANDLE);
      DWORD mode = 0;
      if (handle == nullptr or handle == INVALID_HANDLE_VALUE
          or not GetConsoleMode(handle, &mode)) {
        return true;  // Not a console
      }
      return (mode & ENABLE_VIRTUAL_TERMINAL_PROCESSING) != 0
          or SetConsoleMode(handle, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING)
                 != 0;
#else
      return true;
#endif
    }

  }  // namespace

  bool SinkToConsole::useColor(bool is_terminal,
                               const char *no_color) noexcept {
    return is_terminal and (no_color == nullptr or *no_color == '\0');
  }

  SinkToConsole::SinkToConsole(std::string name,
                               Level level,
                               Stream stream_type,
                               std::optional<bool> with_color,
                               std::optional<ThreadInfoType> thread_info_type,
                               std::optional<size_t> ring_capacity,
                               std::optional<size_t> max_message_length,
                               std::optional<size_t> buffer_size,
                               std::optional<size_t> latency,
                               std::optional<AtFaultReactionType> at_fault,
                               bool with_source_location)
      : Sink(std::move(name),
             level,
             thread_info_type.value_or(ThreadInfoType::NONE),
             ring_capacity.value_or(1u << 6),  // Default: 64 events in a ring
             max_message_length.value_or(
                 1u << 10),                   // Default: 1024 bytes per message
             buffer_size.value_or(1u << 17),  // Default: 128 KB buffer
             latency.value_or(200),           // Default: 200 ms latency
             at_fault.value_or(AtFaultReactionType::IGNORE),
             with_source_location),
        stream_(stream_type == Stream::STDERR
                    ? std::cerr
                    : std::cout),  // Selects output stream
        // Enables or disables colored output; with no value, by the stream
        // and NO_COLOR
        with_color_(
            with_color.value_or(useColor(
                isTerminal(stream_type),
                std::getenv("NO_COLOR")))  // NOLINT(concurrency-mt-unsafe)
            and enableColors(stream_type)),
        // Allocates buffer memory: at least the room of the longest line
        buff_(std::max(max_buffer_size_, lineRoom())) {
    // If a nonzero latency is set, start a worker thread for async logging.
    if (latency_ != std::chrono::milliseconds::zero()) {
      sink_worker_ = std::make_unique<std::thread>([this] { run(); });
    }
  }

  SinkToConsole::~SinkToConsole() {
    // If async logging is enabled, notify the worker thread to finalize.
    if (latency_ != std::chrono::milliseconds::zero()) {
      {
        // Under the lock: the worker checks the flags before it falls asleep
        std::scoped_lock lock(mutex_);
        need_to_finalize_.store(true, std::memory_order_release);
      }
      condvar_.notify_one();
      if (sink_worker_ and sink_worker_->joinable()) {
        sink_worker_->join();
        sink_worker_.reset();
      }
    } else {
      // If async logging is disabled, flush synchronously.
      sync_flush();
    }
  }

  void SinkToConsole::flush() noexcept {
    sync_flush();
  }

  void SinkToConsole::async_flush() noexcept {
    // If latency is nonzero, request the worker thread to flush logs.
    if (latency_ != std::chrono::milliseconds::zero()) {
      // Wake the worker only when the request appears: the flag is reset when
      // a flush takes the request, until then repeated requests are no-ops
      if (not need_to_flush_.load(std::memory_order_relaxed)
          and not need_to_flush_.exchange(true, std::memory_order_acq_rel)) {
        // Under the lock: the worker checks the flags before it falls asleep
        std::scoped_lock lock(mutex_);
        condvar_.notify_one();
      }
    } else {
      // Otherwise, flush in the calling thread.
      internal_flush();
    }
  }

  void SinkToConsole::sync_flush() noexcept {
    need_to_flush_.store(true, std::memory_order_release);
    internal_flush(true);
  }

  SinkToConsole::FlushResult SinkToConsole::internal_flush(
      bool wait, bool bounded) noexcept {
    FlushResult outcome;
    // Runs a flush; called with flush_in_progress_ set
    auto flush_once = [this, bounded, &outcome] {
      const auto number =
          flushes_started_.fetch_add(1, std::memory_order_relaxed) + 1;
      // Pairs with the fence in the waiting branch: either the waiter sees
      // this flush started, or this flush sees the events of the waiter
      std::atomic_thread_fence(std::memory_order_seq_cst);
      // Take the request to flush the stream before counting the events: the
      // requester has queued its events before, so they are counted
      bool flush_stream =
          need_to_flush_.exchange(false, std::memory_order_acq_rel);
      if (std::exchange(stream_flush_held_, false)) {
        flush_stream = true;
      }
      // Only the worker holds events back for the order, and not when all of
      // them must go out: on stop, by the deadline
      events_.hold_back(
          not bounded and not need_to_finalize_.load(std::memory_order_acquire)
          and std::chrono::steady_clock::now()
                  < flush_deadline_.load(std::memory_order_acquire));
      outcome.cut_short = flush_events(
          bounded ? events_.size() : events_.capacity(), flush_stream);
      outcome.hold_time = events_.hold_time();
      // A flush holding events back has not written all the events queued
      // before it: whoever waits for it waits on and flushes itself, and the
      // request it has taken passes on to the flush that writes them, which
      // flushes the stream. Not put back into need_to_flush_: that would
      // wake the worker at once while it holds events back
      if (outcome.hold_time == std::chrono::nanoseconds::zero()) {
        flushes_done_.store(number, std::memory_order_release);
      } else if (flush_stream) {
        stream_flush_held_ = true;
      }
    };
    if (wait) {
      // The caller wants its events written out on return. A flush takes the
      // events queued before it started, so the first flush started after
      // this point does it, whoever runs it: wait for one, or run it here.
      // Pairs with the fence in flush_once()
      std::atomic_thread_fence(std::memory_order_seq_cst);
      const auto started = flushes_started_.load(std::memory_order_relaxed);
      for (size_t attempt = 0;
           flush_in_progress_.test_and_set(std::memory_order_acquire);
           ++attempt) {
        if (flushes_done_.load(std::memory_order_acquire) > started) {
          return outcome;  // Done by another thread
        }
        if (attempt >= 64) {
          std::this_thread::yield();
        }
      }
      flush_once();
      flush_in_progress_.clear(std::memory_order_release);
    } else {
      // NOLINTNEXTLINE(cppcoreguidelines-avoid-do-while)
      do {
        // Pairs with the fence below: either this call sees the flag cleared,
        // or the call that clears it sees the events published before this one
        std::atomic_thread_fence(std::memory_order_seq_cst);
        if (flush_in_progress_.test_and_set(std::memory_order_acquire)) {
          break;  // Another thread is flushing
        }
        flush_once();
        flush_in_progress_.clear(std::memory_order_release);
        // An event published while the flag was held may have been missed
        // both by flush_events() and by its own producer, which found the flag
        // set. The worker takes it, at once if the flush stopped at the limit,
        // otherwise with the next batch; a bounded flush leaves it to the
        // producer, which flushes synchronously after queueing anyway
        std::atomic_thread_fence(std::memory_order_seq_cst);
      } while (not bounded and outcome.cut_short and events_.has_ready());
    }
    return outcome;
  }

  bool SinkToConsole::flush_events(size_t limit, bool flush_stream) noexcept {
    auto *const begin = buff_.data();
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
    auto *const end = buff_.data() + buff_.size();
    auto *ptr = begin;

    // The second of the previous event and its formatted date are kept
    // between calls: they change once a second, and the worker calls this
    // function much more often. Safe without a lock: only one thread runs
    // this function at a time, under flush_in_progress_
    auto &psec = cached_sec_;
    auto &datetime = cached_datetime_;
    // Events appended since the deadline was checked: reading the clock costs
    // more than formatting an event, so it is read once per this many events
    constexpr size_t kDeadlineCheckInterval = 64;
    size_t unchecked = 0;
    std::tm tm{};
    const size_t line_room = lineRoom();

    while (true) {
      bool appended = false;
      if (auto node = take_event(limit)) {  // Retrieve the next log event.
        const auto &event = *node;

        const auto time = event.timestamp().time_since_epoch();
        const auto sec = time / 1s;
        const auto usec = time % 1s / 1us;

        // Format timestamp only when the second changes.
        if (psec != sec) {
          tm = detail::localtime(sec);
          fmt::format_to_n(datetime.data(),
                           datetime.size(),
                           "{:0>2}.{:0>2}.{:0>2} {:0>2}:{:0>2}:{:0>2}",
                           tm.tm_year % 100,
                           tm.tm_mon + 1,
                           tm.tm_mday,
                           tm.tm_hour,
                           tm.tm_min,
                           tm.tm_sec);
          psec = sec;
        }

        // Append timestamp to buffer.
        std::memcpy(ptr, datetime.data(), datetime.size());
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
        ptr = ptr + datetime.size();

        // Apply color if enabled.
        if (with_color_) {
          const auto &style =
              fmt::detail::make_foreground_color<char>(fmt::color::gray);
          auto size = std::end(style) - std::begin(style);
          std::memcpy(ptr, std::begin(style), size);
          // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
          ptr = ptr + size;
        }

        // Append microseconds.
        put_microseconds(ptr, static_cast<uint32_t>(usec));

        if (with_color_) {
          put_reset_style(ptr);  // Reset text style.
        }

        put_separator(ptr);

        // Append thread info based on configuration.
        switch (thread_info_type_) {
          case ThreadInfoType::NAME:
            put_string(ptr, event.thread_name(), 15);
            put_separator(ptr);
            break;
          case ThreadInfoType::ID:
            ptr = fmt::format_to_n(
                      ptr, end - ptr, "T:{:<6}", event.thread_number())
                      .out;
            put_separator(ptr);
            break;
          default:
            break;
        }

        // Append log level.
        if (with_color_) {
          put_level_style(ptr, event.level());
        }
        put_level(ptr, event.level());
        if (with_color_) {
          put_reset_style(ptr);
        }

        put_separator(ptr);

        // Append logger name.
        if (with_color_) {
          put_name_style(ptr);
        }
        put_string(ptr, event.name());
        if (with_color_) {
          put_reset_style(ptr);
        }

        put_separator(ptr);

        // Append place of the call
        if (put_source(ptr, event)) {
          put_separator(ptr);
        }

        // Append log message.
        if (with_color_) {
          put_text_style(ptr, event.level());
        }
        put_string(ptr, event.message());
        if (with_color_) {
          put_reset_style(ptr);
        }

        *ptr++ = '\n';  // NOLINT - Add a new line after the log entry.

        appended = true;
      }

      // Flush buffer if the next event might not fit into it (see
      // lineRoom()), if there are no more events to process, or if it's
      // time to flush.
      if (std::cmp_less(end - ptr, line_room) or (not appended)
          or (++unchecked % kDeadlineCheckInterval == 0
              and std::chrono::steady_clock::now()
                      >= flush_deadline_.load(std::memory_order_acquire))) {
        flush_deadline_.store(std::chrono::steady_clock::now() + latency_,
                              std::memory_order_release);
        stream_.write(begin, ptr - begin);  // Output to console.
        ptr = begin;                        // Reset buffer pointer.
      }

      if (appended) {
        continue;  // Take the next event
      }

      // Nothing more to take: push written data out if requested
      if (flush_stream) {
        stream_.flush();  // Ensure logs are printed immediately.
      }
      // Nothing more to take, unless the limit is exhausted
      return limit == 0;
    }
  }

  size_t SinkToConsole::lineRoom() const noexcept {
    // sizeof(Event) covers the line prefix: the time, the thread, the level
    // and the logger name with their separators
    return sizeof(Event) + max_message_length_ + kMaxSourceLength
         + (with_color_ ? kMaxColorBytes : 0);
  }

  void SinkToConsole::run() {
    // Set the thread name for debugging and logging purposes.
    util::setThreadName("log:" + name_);

    // Initialize the next flush time with the current time.
    flush_deadline_.store(std::chrono::steady_clock::now(),
                          std::memory_order_relaxed);

    auto wake_up = flush_deadline_.load(std::memory_order_relaxed);
    while (true) {
      {
        std::unique_lock lock(mutex_);
        // Wait until the wake-up time or until a flush request is received.
        condvar_.wait_until(lock, wake_up, [this] {
          return need_to_flush_.load(std::memory_order_relaxed)
              or need_to_finalize_.load(std::memory_order_relaxed);
        });
      }

      // Perform flushing of accumulated log messages.
      const auto flushed = internal_flush(false, false);

      // If finalization is requested and all events are processed, exit the
      // loop.
      if (need_to_finalize_.load(std::memory_order_acquire)
          && events_.size() == 0) {
        return;
      }

      wake_up = flush_deadline_.load(std::memory_order_acquire);
      const auto now = std::chrono::steady_clock::now();
      // Events keep coming after a flush has taken all it could: let more
      // of them gather in the queue instead of writing a few at a time. The
      // wait is cut short by a request to flush or stop, and by a producer
      // finding the queue filling up; flush() does not wait for the worker
      if (not flushed.cut_short and events_.has_ready()) {
        wake_up = std::min(wake_up, now + kBatchWait);
      }
      // Events held back for the order may go out by then, whether or not
      // the producer they wait for has published
      if (flushed.hold_time != std::chrono::nanoseconds::zero()) {
        wake_up = std::min(
            wake_up,
            now
                + std::chrono::duration_cast<
                    std::chrono::steady_clock::duration>(flushed.hold_time));
      }
    }
  }

}  // namespace soralog

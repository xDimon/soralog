/**
 * Copyright Soramitsu Co., 2021-2023
 * Copyright Quadrivium Co., 2023
 * All Rights Reserved
 * SPDX-License-Identifier: Apache-2.0
 */

#include <soralog/impl/sink_to_syslog.hpp>

#include <chrono>
#include <cstdint>
#include <thread>

#include <syslog.h>

#include <soralog/internals.hpp>

namespace soralog {

  namespace {

    // Separator used between logical parts of a log record.
    // It can be any substring or symbol: space, tab, etc.
    // Double space is chosen to differentiate from a single space.
    constexpr std::string_view separator = "  ";

    // Appends the separator sequence to the buffer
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

    // Writes the log level string representation to the buffer
    void put_level(char *&ptr, Level level) {
      const char *str = levelToStr(level);
      // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
      while (auto c = *str++) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
        *ptr++ = c;
      }
    }

    // Writes the short log level character representation to the buffer
    void put_level_short(char *&ptr, Level level) {
      // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
      *ptr++ = levelToChar(level);
    }

    // Writes a string to the buffer
    template <typename T>
    void put_string(char *&ptr, const T &name) {
      for (auto c : name) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
        *ptr++ = c;
      }
    }

    // Writes a string to the buffer with a specified width, padding if needed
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
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
        *ptr++ = ' ';
      }
    }

  }  // namespace

  // NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
  std::atomic_bool SinkToSyslog::syslog_is_opened_{false};

  SinkToSyslog::SinkToSyslog(std::string name,
                             Level level,
                             std::string ident,
                             std::optional<ThreadInfoType> thread_info_type,
                             std::optional<size_t> capacity,
                             std::optional<size_t> max_message_length,
                             std::optional<size_t> buffer_size,
                             std::optional<size_t> latency,
                             std::optional<AtFaultReactionType> at_fault,
                             bool with_source_location)
      : Sink(std::move(name),
             level,
             thread_info_type.value_or(ThreadInfoType::NONE),
             capacity.value_or(1u << 11),            // Default: 2048 events
             max_message_length.value_or(1u << 10),  // Default: 1024 bytes
             buffer_size.value_or(1u << 22),         // Default: 4 MB
             latency.value_or(1000),                 // Default: 1 second
             at_fault.value_or(AtFaultReactionType::IGNORE),
             with_source_location),
        ident_(std::move(ident)),
        buff_(max_buffer_size_) {
    bool false_v = false;
    // Ensures only one instance of SinkToSyslog can be active at a time
    if (not syslog_is_opened_.compare_exchange_strong(
            false_v, true, std::memory_order_acq_rel)) {
      throw std::runtime_error(
          "SinkToSyslog has not been created: Syslog is already open");
    }

    // Initialize syslog with process ID logging enabled
    openlog(ident_.c_str(), LOG_PID | LOG_NDELAY, LOG_USER);

    // If latency is configured, start the worker thread for asynchronous
    // logging
    if (latency_ != std::chrono::milliseconds::zero()) {
      sink_worker_ = std::make_unique<std::thread>([this] { run(); });
    }
  }

  SinkToSyslog::~SinkToSyslog() {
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
      sync_flush();
    }
    closelog();
    syslog_is_opened_.store(false, std::memory_order_release);
  }

  void SinkToSyslog::flush() noexcept {
    sync_flush();
  }

  void SinkToSyslog::async_flush() noexcept {
    if (latency_ != std::chrono::milliseconds::zero()) {
      // Wake the worker only when the request appears: the flag is reset by
      // the flush draining the queue, until then repeated requests are no-ops
      if (not need_to_flush_.load(std::memory_order_relaxed)
          and not need_to_flush_.exchange(true, std::memory_order_acq_rel)) {
        // Under the lock: the worker checks the flags before it falls asleep
        std::scoped_lock lock(mutex_);
        condvar_.notify_one();
      }
    } else {
      internal_flush();
    }
  }

  void SinkToSyslog::sync_flush() noexcept {
    need_to_flush_.store(true, std::memory_order_release);
    internal_flush(true);
  }

  void SinkToSyslog::internal_flush(bool wait, bool bounded) noexcept {
    // Runs a flush; called with flush_in_progress_ set
    auto flush_once = [this, bounded] {
      const auto number =
          flushes_started_.fetch_add(1, std::memory_order_relaxed) + 1;
      // Pairs with the fence in the waiting branch: either the waiter sees
      // this flush started, or this flush sees the events of the waiter
      std::atomic_thread_fence(std::memory_order_seq_cst);
      flush_events(bounded ? events_.size() : events_.capacity());
      flushes_done_.store(number, std::memory_order_release);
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
          return;  // Done by another thread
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
        // set. The worker takes it; a bounded flush leaves it to the producer,
        // which flushes synchronously after queueing anyway
        std::atomic_thread_fence(std::memory_order_seq_cst);
      } while (not bounded and events_.has_ready());
    }
  }

  void SinkToSyslog::flush_events(size_t limit) noexcept {
    // Move the deadline, otherwise the idle worker would wake up immediately
    // again and again
    next_flush_.store(std::chrono::steady_clock::now() + latency_,
                      std::memory_order_release);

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
    std::tm tm{};

    while (true) {
      auto node = take_event(limit);
      if (node) {
        const auto &event = *node;

        // Determine syslog priority based on log level
        bool must_log = true;
        int priority = 8;
        switch (event.level()) {
          case Level::OFF:
            must_log = false;
            break;
          case Level::FATAL:
          case Level::CRITICAL:
            priority = LOG_EMERG;  // System is unusable
            break;
          case Level::ERROR:
            priority = LOG_ALERT;  // Action must be taken immediately
            break;
          case Level::WARN:
            priority = LOG_WARNING;  // Warning conditions
            break;
          case Level::INFO:
            priority = LOG_NOTICE;  // Normal but significant condition
            break;
          case Level::VERBOSE:
            priority = LOG_INFO;  // Informational
            break;
          case Level::DEBUG:
            priority = LOG_DEBUG;  // Debug-level messages
            break;
          case Level::TRACE:  // syslog must not log trace messages
            [[fallthrough]];
          default:
            must_log = false;
            break;
        }
        if (not must_log) {
          continue;
        }

        ptr = begin;

        // Extract timestamp
        const auto time = event.timestamp().time_since_epoch();
        const auto sec = time / 1s;
        const auto usec = time % 1s / 1us;

        // Convert timestamp to a formatted datetime string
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

        // Write timestamp
        std::memcpy(ptr, datetime.data(), datetime.size());
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
        ptr = ptr + datetime.size();
        put_microseconds(ptr, static_cast<uint32_t>(usec));
        put_separator(ptr);

        // Write thread information
        switch (thread_info_type_) {
          case ThreadInfoType::NAME:
            put_string(ptr, event.thread_name());
            put_separator(ptr);
            break;

          case ThreadInfoType::ID:
            ptr =
                fmt::format_to_n(ptr, end - ptr, "T:{}", event.thread_number())
                    .out;
            put_separator(ptr);
            break;

          default:
            break;
        }

        // Write log level
        put_level(ptr, event.level());
        put_separator(ptr);

        // Write logger name
        put_string(ptr, event.name());
        put_separator(ptr);

        // Write place of the call
        if (put_source(ptr, event)) {
          put_separator(ptr);
        }

        // Write log message
        put_string(ptr, event.message());
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
        *ptr++ = '\0';

        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg,hicpp-vararg)
        syslog(priority, "%s", begin);
      }

      if (not node) {
        need_to_flush_.store(false, std::memory_order_release);
        break;
      }
    }
  }

  void SinkToSyslog::run() {
    // Set the thread name for debugging purposes
    util::setThreadName("log:" + name_);

    // Initialize the next flush time to the current moment
    next_flush_.store(std::chrono::steady_clock::now(),
                      std::memory_order_relaxed);

    while (true) {
      {
        std::unique_lock lock(mutex_);

        // Wait until the next scheduled flush time or until explicitly notified
        condvar_.wait_until(
            lock, next_flush_.load(std::memory_order_relaxed), [this] {
              return need_to_flush_.load(std::memory_order_relaxed)
                  or need_to_finalize_.load(std::memory_order_relaxed);
            });
      }

      // Perform a flush operation to write logs to syslog
      internal_flush(false, false);

      // If finalization is requested and there are
      // no pending events, exit the loop
      if (need_to_finalize_.load(std::memory_order_acquire)
          && events_.size() == 0) {
        return;
      }
    }
  }
}  // namespace soralog

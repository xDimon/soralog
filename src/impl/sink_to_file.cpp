/**
 * Copyright Soramitsu Co., 2021-2023
 * Copyright Quadrivium Co., 2023
 * All Rights Reserved
 * SPDX-License-Identifier: Apache-2.0
 */

#include <soralog/impl/sink_to_file.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <thread>
#include <utility>

#include <soralog/internals.hpp>

#if __has_include(<sysexits.h>)
#include <sysexits.h>
#endif

namespace soralog {

  namespace {

    // Separator used between logical parts of a log record.
    // Can be any substring or character (space, tab, etc.).
    // A double space is chosen to distinguish it from a single space.
    constexpr std::string_view separator = "  ";

#ifdef EX_IOERR
    constexpr int io_error_exit_code = EX_IOERR;
#else
    // Windows has no <sysexits.h>; the value of EX_IOERR from there
    constexpr int io_error_exit_code = 74;
#endif

    // How long the worker lets events gather in the queue while they keep
    // coming: one write per this time instead of one per a few events. Far
    // below the least nonzero latency, and never past its deadline
    constexpr auto kBatchWait = std::chrono::microseconds(100);

    // Events come fast enough for the worker to let them gather when they
    // arrive at least once per this time on average, 200,000 a second.
    // Slower, the worker sleeps until the queue fills up or the latency is
    // due, as it writes a few at a time otherwise
    constexpr auto kBatchEventGap = std::chrono::microseconds(5);

    /**
     * @brief Inserts a separator into the buffer.
     * @param ptr Reference to the pointer where the separator should be
     * written.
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
     * @brief Writes the textual representation of the log level into the
     * buffer.
     * @param ptr Reference to the pointer where the log level should be
     * written.
     * @param level The log level to be written.
     */
    void put_level(char *&ptr, Level level) {
      // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
      const char *const end = ptr + 8;  // Ensuring fixed width
      const char *str = levelToStr(level);
      // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
      while (auto c = *str++) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
        *ptr++ = c;
      }
      while (ptr < end) {  // Pad with spaces to maintain alignment
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
        *ptr++ = ' ';
      }
    }

    /**
     * @brief Writes a single-character representation of the log level.
     * @param ptr Reference to the pointer where the character should be
     * written.
     * @param level The log level to be written.
     */
    void put_level_short(char *&ptr, Level level) {
      // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
      *ptr++ = levelToChar(level);
    }

    /**
     * @brief Writes a string into the buffer.
     * @tparam T Type of the string (std::string, std::string_view, or
     * C-string).
     * @param ptr Reference to the pointer where the string should be written.
     * @param name The string to write.
     */
    template <typename T>
    void put_string(char *&ptr, const T &name) {
      for (auto c : name) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
        *ptr++ = c;
      }
    }

    /**
     * @brief Writes a string into the buffer with a fixed width, padding if
     * necessary.
     * @tparam T Type of the string (std::string, std::string_view, or
     * C-string).
     * @param ptr Reference to the pointer where the string should be written.
     * @param name The string to write.
     * @param width The fixed width to write. If the string is shorter, it is
     * padded.
     */
    template <typename T>
    void put_string(char *&ptr, const T &name, size_t width) {
      if (width == 0) {
        return;
      }
      for (auto c : name) {
        // Stop at null terminator or when width is exhausted
        if (c == '\0' or width == 0) {
          break;
        }
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
        *ptr++ = c;
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
        --width;
      }
      while (width--) {  // Pad remaining space with spaces
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
        *ptr++ = ' ';
      }
    }

  }  // namespace

  SinkToFile::SinkToFile(std::string name,
                         Level level,
                         std::filesystem::path path,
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
             ring_capacity.value_or(1u << 11),       // Default: 2048 events
             max_message_length.value_or(1u << 10),  // Default: 1024 bytes
             buffer_size.value_or(1u << 22),         // Default: 4 MB
             latency.value_or(1000),                 // Default: 1 sec
             at_fault.value_or(AtFaultReactionType::WAIT),
             with_source_location),
        path_(std::move(path)) {
    // A buffer holds one line at least: the next line is formatted only
    // while this much room is left (sizeof(Event) covers the line prefix,
    // the message and the place of the call are added on top)
    const auto line = sizeof(Event) + max_message_length_ + kMaxSourceLength;
    // Open the log file in append mode
    if (auto error = out_.open(path_)) {
      // If the file cannot be opened, print an error message to stderr
      std::cerr << "Can't open log file '" << path_ << "': " << error.message()
                << '\n';
      buff_.resize(std::max(max_buffer_size_, line));
    } else if (latency_ != std::chrono::milliseconds::zero()) {
      // If the sink operates with a delay (latency), start the background
      // worker thread and the thread writing what it formats. The buffer is
      // split between them
      const auto half = std::max(max_buffer_size_ / 2, line);
      buff_.resize(half);
      spare_.resize(half);
      io_thread_ = std::make_unique<std::thread>([this] { write_loop(); });
      try {
        sink_worker_ = std::make_unique<std::thread>([this] { run(); });
      } catch (...) {
        // No destructor runs for a sink not constructed: stop the writer here
        stop_writer();
        throw;
      }
    } else {
      buff_.resize(std::max(max_buffer_size_, line));
    }
  }

  SinkToFile::~SinkToFile() {
    if (latency_ != std::chrono::milliseconds::zero()) {
      // If latency-based flushing is enabled,
      // signal the worker thread to finalize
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
      // The worker has handed everything over: the writer writes it out and
      // stops
      stop_writer();
    } else {
      // If there's no latency-based flushing,
      // perform an immediate flush on destruction
      sync_flush();
    }
  }

  void SinkToFile::flush() noexcept {
    sync_flush();
  }

  void SinkToFile::async_flush() noexcept {
    if (latency_ != std::chrono::milliseconds::zero()) {
      // If latency is enabled, set the flush flag and notify the worker thread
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

  void SinkToFile::sync_flush() noexcept {
    need_to_flush_.store(true, std::memory_order_release);
    internal_flush(true);
  }

  void SinkToFile::drain() noexcept {
    internal_flush(true, true, false);
  }

  SinkToFile::FlushResult SinkToFile::internal_flush(
      bool wait, bool bounded, bool until_written) noexcept {
    FlushResult outcome;
    // Runs a flush; called with flush_in_progress_ set
    auto flush_once = [this, bounded, until_written, &outcome] {
      const auto number =
          flushes_started_.fetch_add(1, std::memory_order_relaxed) + 1;
      // Pairs with the fence in the waiting branch: either the waiter sees
      // this flush started, or this flush sees the events of the waiter
      std::atomic_thread_fence(std::memory_order_seq_cst);
      // Take the request to flush before counting the events: the requester
      // has queued its events before, so they are counted
      need_to_flush_.exchange(false, std::memory_order_acq_rel);
      const bool finalize = need_to_finalize_.load(std::memory_order_acquire);
      // Only the worker holds events back for the order, and not when all of
      // them must go out: on stop, before reopening the file, by the deadline
      events_.hold_back(
          not bounded and not finalize
          and not need_to_rotate_.load(std::memory_order_acquire)
          and std::chrono::steady_clock::now()
                  < flush_deadline_.load(std::memory_order_acquire));
      // What is formatted while the writer is busy may be kept for later,
      // unless the sink stops or the caller waits for it to be written
      const auto result =
          flush_events(bounded ? events_.size() : events_.capacity(),
                       (bounded and until_written) or finalize);
      outcome.cut_short = result.cut_short;
      outcome.hold_time = events_.hold_time();
      outcome.kept = result.kept;
      outcome.taken += result.taken;
      // A flush holding events back or keeping formatted data has not handed
      // over all the events queued before it: whoever waits for it waits on
      // and flushes itself
      if (outcome.hold_time == std::chrono::nanoseconds::zero()
          and not outcome.kept) {
        flushes_done_.store(number, std::memory_order_release);
      }
      return result.reopened;
    };
    bool reopened = false;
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
          // Done by another thread: what it has handed over may still be
          // being written
          if (until_written) {
            wait_written(handed_count());
          }
          return outcome;
        }
        if (attempt >= 64) {
          std::this_thread::yield();
        }
      }
      reopened = flush_once();
      const auto handed = until_written ? handed_count() : 0;
      flush_in_progress_.clear(std::memory_order_release);
      // The worker goes on formatting while this thread waits for the writer
      wait_written(handed);
    } else {
      // NOLINTNEXTLINE(cppcoreguidelines-avoid-do-while)
      do {
        // Pairs with the fence below: either this call sees the flag cleared,
        // or the call that clears it sees the events published before this one
        std::atomic_thread_fence(std::memory_order_seq_cst);
        if (flush_in_progress_.test_and_set(std::memory_order_acquire)) {
          break;  // Another thread is flushing
        }
        reopened |= flush_once();
        flush_in_progress_.clear(std::memory_order_release);
        // An event published while the flag was held may have been missed
        // both by flush_events() and by its own producer, which found the flag
        // set. The worker takes it, at once if the flush stopped at the limit,
        // otherwise with the next batch; a bounded flush leaves it to the
        // producer, which flushes synchronously after queueing anyway
        std::atomic_thread_fence(std::memory_order_seq_cst);
      } while (not bounded and outcome.cut_short and events_.has_ready());
    }

    // Outside of the flush: push() may flush synchronously and wait for it
    if (reopened) {
      push("Soralog", Level::INFO, "Log-file has been reopened");
    }
    return outcome;
  }

  SinkToFile::FlushResult SinkToFile::flush_events(size_t limit,
                                                   bool complete) noexcept {
    FlushResult outcome;
    // Pointer to the begin of the buffer
    auto *begin = buff_.data();
    // Pointer to the end of the buffer
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
    auto *end = buff_.data() + buff_.size();
    // Data kept from the flush before goes first
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
    auto *ptr = begin + buffered_;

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
    // Struct to store timestamp breakdown
    std::tm tm{};

    while (true) {
      bool appended = false;
      if (auto node = take_event(
              limit)) {  // Retrieve an event from the circular buffer
        const auto &event = *node;

        // Extract timestamp details
        const auto time = event.timestamp().time_since_epoch();
        const auto sec = time / 1s;
        const auto usec = time % 1s / 1us;

        if (psec != sec) {  // Format timestamp only if second has changed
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

        // Write thread info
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
        *ptr++ = '\n';

        appended = true;
        ++outcome.taken;
      }

      // Hand the buffer over for writing when the next event might not fit
      // into it (sizeof(Event) covers the line prefix, the message and the
      // place of the call are added on top), when nothing more is to take,
      // or when the latency deadline has passed
      const bool full = static_cast<size_t>(end - ptr)
                      < sizeof(Event) + max_message_length_ + kMaxSourceLength;
      if (full or not appended
          or (++unchecked % kDeadlineCheckInterval == 0
              and std::chrono::steady_clock::now()
                      >= flush_deadline_.load(std::memory_order_acquire))) {
        // Move the deadline even if there is nothing to write, otherwise
        // the idle worker would wake up immediately again and again
        flush_deadline_.store(std::chrono::steady_clock::now() + latency_,
                              std::memory_order_release);

        buffered_ = static_cast<size_t>(ptr - begin);
        // A full buffer goes at once, after the writer finishes the one
        // before; otherwise the data waits in the buffer while the writer is
        // busy, unless the flush must hand everything over
        if (buffered_ != 0 and hand_over(full or (complete and not appended))) {
          // Fill the other half next
          begin = buff_.data();
          // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
          end = buff_.data() + buff_.size();
          ptr = begin;
        }
      }

      if (appended) {
        continue;  // Take the next event
      }

      // Nothing more to take, unless the limit is exhausted; the data handed
      // over is in the file already or is being written, out_ has no buffer
      outcome.cut_short = limit == 0;
      break;
    }
    outcome.kept = buffered_ != 0;

    // Handle log file rotation if needed
    bool true_v = true;
    if (need_to_rotate_.compare_exchange_weak(
            true_v, false, std::memory_order_acq_rel)) {
      // What is formatted before goes to the file open before: hand it over
      // and wait for the writer to finish, then the file is not in use
      if (buffered_ != 0) {
        hand_over(true);
      }
      wait_written(handed_count());
      outcome.kept = false;
      // The file open before stays open if the new one can't be open
      const bool was_open = out_.is_open();
      if (auto error = out_.open(path_)) {
        std::cerr << "Can't " << (was_open ? "re-" : "") << "open log file '"
                  << path_ << "': " << error.message() << '\n';
        std::cerr.flush();
        return outcome;
      }
      outcome.reopened = true;
    }
    return outcome;
  }

  bool SinkToFile::hand_over(bool wait) noexcept {
    const std::span<const char> data(buff_.data(), buffered_);
    if (not io_thread_) {
      write_out(data);
      buffered_ = 0;
      return true;
    }
    {
      std::unique_lock lock(write_mutex_);
      if (written_ != handed_) {
        if (not wait) {
          // The writer is busy with the other half: it wakes the worker when
          // done, and the worker hands the data over then
          wake_worker_ = true;
          return false;
        }
        written_cv_.wait(lock, [this] { return written_ == handed_; });
      }
      job_ = data;
      ++handed_;
    }
    write_cv_.notify_one();
    // The writer has finished the other half: it is free to be filled
    std::swap(buff_, spare_);
    buffered_ = 0;
    return true;
  }

  void SinkToFile::stop_writer() noexcept {
    if (not io_thread_ or not io_thread_->joinable()) {
      return;
    }
    {
      std::scoped_lock lock(write_mutex_);
      stop_writer_ = true;
    }
    write_cv_.notify_one();
    io_thread_->join();
    io_thread_.reset();
  }

  size_t SinkToFile::handed_count() noexcept {
    if (not io_thread_) {
      return 0;
    }
    std::scoped_lock lock(write_mutex_);
    return handed_;
  }

  void SinkToFile::wait_written(size_t count) noexcept {
    if (not io_thread_) {
      return;  // Written in the calling thread
    }
    std::unique_lock lock(write_mutex_);
    written_cv_.wait(lock, [this, count] { return written_ >= count; });
  }

  void SinkToFile::write_loop() {
    // The prefix is that of the worker: both threads are the background
    util::setThreadName("log:io:" + name_);

    std::unique_lock lock(write_mutex_);
    while (true) {
      write_cv_.wait(lock,
                     [this] { return written_ != handed_ or stop_writer_; });
      if (written_ == handed_) {
        return;  // Stopped, and all handed over is written
      }
      const auto data = job_;
      lock.unlock();

      write_out(data);

      lock.lock();
      ++written_;
      const bool wake = std::exchange(wake_worker_, false);
      lock.unlock();
      written_cv_.notify_all();
      if (wake) {
        async_flush();
      }
      lock.lock();
    }
  }

  void SinkToFile::write_out(std::span<const char> data) noexcept {
    std::chrono::seconds attempt_delay{1};
    while (not data.empty()) {  // Retry writing to log file on failure
      const auto result = out_.write(data);
      // What is written is not written again
      data = data.subspan(result.written);

      if (result.error) {  // Handle I/O failures
        // Out of disk space may pass; any other error may be cured by
        // reopening the file
        const bool no_space = result.error == std::errc::no_space_on_device;
        std::cerr << "Can't write log file '" << path_
                  << "': " << result.error.message() << '\n';
        std::cerr.flush();

        switch (at_fault_) {
          case AtFaultReactionType::TERMINATE: {
            constexpr std::string_view fatal =
                "Fatal: can't write log file, terminating\n";
            out_.write(fatal);
            out_.close();
            // End the process at once, without destructors of static
            // objects: run in this thread, they may destroy the sink and so
            // wait for this very thread, or for those waiting for it
            std::fflush(nullptr);
            std::_Exit(io_error_exit_code);
          }

          case AtFaultReactionType::WAIT:
            std::this_thread::sleep_for(attempt_delay);
            attempt_delay =
                std::min(attempt_delay * 2, std::chrono::seconds(60));
            if (not no_space) {
              while (true) {  // Try reopening the log file
                auto error = out_.open(path_);
                if (not error) {
                  break;  // Leave loop of trying to reopen a log-file
                }
                std::cerr << "Can't re-open log file '" << path_
                          << "': " << error.message() << ". Waiting for "
                          << attempt_delay.count() << " seconds...\n";
                std::cerr.flush();
                std::this_thread::sleep_for(attempt_delay);
                attempt_delay =
                    std::min(attempt_delay * 2, std::chrono::seconds(60));
              }
            }
            continue;

          case AtFaultReactionType::IGNORE:
            break;  // Ignore the failure
        }
      }
      break;  // Leave loop of trying to write into log-file
    }
  }

  void SinkToFile::rotate() noexcept {
    // Mark that a log rotation is needed
    need_to_rotate_.store(true, std::memory_order_release);
    // Ensure pending logs are flushed before rotating the file
    async_flush();
  }

  void SinkToFile::run() {
    // Set the thread name for easier debugging
    util::setThreadName("log:" + name_);

    // Initialize the next flush time
    flush_deadline_.store(std::chrono::steady_clock::now(),
                          std::memory_order_relaxed);

    auto wake_up = flush_deadline_.load(std::memory_order_relaxed);
    auto flush_end = std::chrono::steady_clock::now();
    while (true) {
      {
        std::unique_lock lock(mutex_);
        // Wait until the wake-up time or until a condition is notified
        condvar_.wait_until(lock, wake_up, [this] {
          return need_to_flush_.load(std::memory_order_relaxed)
              or need_to_finalize_.load(std::memory_order_relaxed);
        });
      }

      // Perform a flush of buffered log events
      const auto flushed = internal_flush(false, false);

      // If finalization is requested, the event queue is empty and all is
      // handed over to the writer, exit the loop
      if (need_to_finalize_.load(std::memory_order_acquire)
          && events_.size() == 0 && not flushed.kept) {
        return;
      }

      wake_up = flush_deadline_.load(std::memory_order_acquire);
      const auto now = std::chrono::steady_clock::now();
      // Events keep coming after a flush has taken all it could: let more
      // of them gather in the queue instead of writing a few at a time. The
      // wait is cut short by a request to flush, rotate or stop, and by a
      // producer finding the queue filling up; flush() does not wait for the
      // worker.
      // Coming is judged by the events taken since the previous flush ended:
      // the flush ends a moment after the last event is taken, as the writer
      // writes it out, so the events published since tell little
      const auto since = now - flush_end;
      flush_end = now;
      if (not flushed.cut_short
          and kBatchEventGap
                      * static_cast<std::chrono::microseconds::rep>(
                          flushed.taken)
                  >= since) {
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

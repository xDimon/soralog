/**
 * Copyright Soramitsu Co., 2021-2023
 * Copyright Quadrivium Co., 2023
 * All Rights Reserved
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <soralog/sink.hpp>

#include <array>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>

namespace soralog {
  using namespace std::chrono_literals;

  /**
   * @class SinkToConsole
   * @brief A sink that outputs log messages to the console (stdout or stderr).
   *
   * This sink allows logging to either `stdout` or `stderr`, optionally
   * supporting colored output. It can buffer messages and flush them
   * asynchronously to improve performance.
   */
  class SinkToConsole final : public Sink {
   public:
    /**
     * @enum Stream
     * @brief Specifies the output stream for log messages.
     */
    enum class Stream : uint8_t {
      STDOUT = 1,  ///< Standard output stream.
      STDERR = 2   ///< Standard error stream.
    };

    SinkToConsole() = delete;
    SinkToConsole(SinkToConsole &&) noexcept = delete;
    SinkToConsole(const SinkToConsole &) = delete;
    SinkToConsole &operator=(SinkToConsole &&) noexcept = delete;
    SinkToConsole &operator=(const SinkToConsole &) = delete;

    /**
     * @brief Whether a console sink with automatic color writes colors.
     *
     * It does if its stream goes to a terminal and the NO_COLOR environment
     * variable is not set or empty (https://no-color.org). Decided once, when
     * the sink is constructed.
     * @param is_terminal The stream of the sink goes to a terminal.
     * @param no_color Value of NO_COLOR, nullptr if it is not set.
     */
    static bool useColor(bool is_terminal, const char *no_color) noexcept;

    /**
     * @brief Constructs a console sink for logging.
     * @param name Name of the sink.
     * @param level Minimum logging level.
     * @param stream_type Target output stream (stdout or stderr).
     * @param with_color Colored output: true - always (unless a Windows
     * console refuses the escape sequences), false - never, no value -
     * automatic, see useColor(); false by default.
     * @param thread_info_type Optional thread info inclusion.
     * @param ring_capacity Optional capacity of a ring of the event queue,
     * in events: of the only ring, or of each ring with a ring per thread
     * (see SORALOG_RING_PER_THREAD).
     * @param max_message_length Optional max log message length.
     * @param buffer_size Optional total buffer size.
     * @param latency Optional max time before automatic flush.
     * @param at_fault Optional reaction type in case of failure (not used
     * by this sink).
     * @param with_source_location Whether to write the place of a logging
     * call, as "file:line"; false by default.
     */
    SinkToConsole(std::string name,
                  Level level,
                  Stream stream_type,
                  std::optional<bool> with_color = false,
                  std::optional<ThreadInfoType> thread_info_type = {},
                  std::optional<size_t> ring_capacity = {},
                  std::optional<size_t> max_message_length = {},
                  std::optional<size_t> buffer_size = {},
                  std::optional<size_t> latency = {},
                  std::optional<AtFaultReactionType> at_fault = {},
                  bool with_source_location = false);

    /**
     * @brief Destroys the console sink, ensuring proper cleanup.
     */
    ~SinkToConsole() override;

    /**
     * @brief Rotates the log (not applicable for console output).
     */
    void rotate() noexcept override {}

    /**
     * @brief Immediately flushes buffered log messages to the console.
     */
    void flush() noexcept override;

   protected:
    /**
     * @brief Requests flushing without waiting: wakes the worker, or
     * flushes in the calling thread at zero latency.
     */
    void async_flush() noexcept override;

    /**
     * @brief Returns when the events queued before the call are written:
     * flushes them in the calling thread, or waits for a flush that another
     * thread has started.
     */
    void sync_flush() noexcept override;

   private:
    /**
     * @brief Runs the background worker for log processing.
     */
    void run();

    /// Outcome of a flush.
    struct FlushResult {
      /// The limit has cut the flush short. Otherwise the queue has given
      /// out all it could: it is empty, its next event is not published yet,
      /// or the events are held back.
      bool cut_short = false;
      /// Events are held back to keep the order: time until they may go
      /// out; zero if none are.
      std::chrono::nanoseconds hold_time{};
    };

    /**
     * @brief Writes out queued events.
     * @param wait Wait for the thread flushing now, if any, and write out the
     * rest after it; otherwise leave the work to that thread.
     * @param bounded Take only the events queued before the flush started, so
     * that a producer flushing does not drain the events of others endlessly;
     * otherwise up to the capacity, enough for the worker to batch writes,
     * and the events may be held back for the order.
     * @return Outcome of the last flush: whether the limit has cut it short,
     * if not the worker may let more events gather before the next one; how
     * long events are held back.
     */
    FlushResult internal_flush(bool wait = false, bool bounded = true) noexcept;

    /**
     * @brief Writes out queued events; called with flush_in_progress_ set.
     * @param limit Maximum number of events to write out.
     * @param flush_stream Flush the output stream when done.
     * @return True if the limit has cut the flush short, see
     * FlushResult::cut_short.
     */
    bool flush_events(size_t limit, bool flush_stream) noexcept;

    /**
     * @brief Room the longest line may take in the buffer: the prefix, the
     * place of the call, the message and, with colors, their escape
     * sequences.
     */
    size_t lineRoom() const noexcept;

    /// Reference to the output stream (stdout or stderr).
    std::ostream &stream_;

    /// Enables colored output if true.
    const bool with_color_;

    /// Worker thread for handling asynchronous log flushing.
    std::unique_ptr<std::thread> sink_worker_{};

    /// Buffer for storing messages before writing to the console.
    std::vector<char> buff_;

    /// Mutex for the worker to sleep on and to be woken up.
    std::mutex mutex_;

    /// Condition variable for signaling the worker thread.
    std::condition_variable condvar_;

    /// Flag indicating that the sink is shutting down.
    std::atomic_bool need_to_finalize_ = false;

    /// Request to flush: wakes the worker and makes the next flush flush the
    /// output stream too.
    std::atomic_bool need_to_flush_ = false;

    /// Latency deadline: the worker writes by then at the latest, earlier if
    /// needed, and holds no events back for the order past it. Moved latency
    /// ahead each time a flush writes its buffer out.
    std::atomic<std::chrono::steady_clock::time_point> flush_deadline_ =
        std::chrono::steady_clock::time_point();

    /// Flag to prevent concurrent flushing operations.
    std::atomic_flag flush_in_progress_{};
    /// Number of flushes started; changed only under flush_in_progress_.
    std::atomic_size_t flushes_started_ = 0;
    /// Number of the last finished flush; changed only under
    /// flush_in_progress_.
    std::atomic_size_t flushes_done_ = 0;
    /// A request to flush the stream taken by a flush holding events back:
    /// the events of the requester may be among them, so the next flush
    /// flushes the stream for it. Under flush_in_progress_
    bool stream_flush_held_ = false;

    /// Second of the last formatted date, kept between flushes
    int64_t cached_sec_ = -1;
    /// "YY.MM.DD HH:MM:SS" of that second
    std::array<char, 17> cached_datetime_{};
  };

}  // namespace soralog

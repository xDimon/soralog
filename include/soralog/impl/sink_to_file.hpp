/**
 * Copyright Soramitsu Co., 2021-2023
 * Copyright Quadrivium Co., 2023
 * All Rights Reserved
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <soralog/impl/file_writer.hpp>
#include <soralog/sink.hpp>

#include <array>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <span>
#include <thread>

namespace soralog {
  using namespace std::chrono_literals;

  /**
   * @class SinkToFile
   * @brief A sink that writes log messages to a file.
   *
   * This sink logs messages to a specified file, supporting buffering
   * and asynchronous flushing. With nonzero latency a background worker
   * thread handles log processing to minimize performance impact: it
   * formats events into one half of the buffer while a writer thread writes
   * the other half out, so that a slow write does not stop the queue from
   * being drained.
   */
  class SinkToFile final : public Sink {
   public:
    SinkToFile() = delete;
    SinkToFile(SinkToFile &&) noexcept = delete;
    SinkToFile(const SinkToFile &) = delete;
    SinkToFile &operator=(SinkToFile &&) noexcept = delete;
    SinkToFile &operator=(const SinkToFile &) = delete;

    /**
     * @brief Constructs a file sink for logging.
     * @param name Name of the sink.
     * @param level Minimum logging level.
     * @param path File path for log output.
     * @param thread_info_type Optional thread info inclusion.
     * @param ring_capacity Optional capacity of a ring of the event queue,
     * in events: of the only ring, or of each ring with a ring per thread
     * (see SORALOG_RING_PER_THREAD).
     * @param max_message_length Optional maximum log message length.
     * @param buffer_size Optional total buffer size; with nonzero latency it
     * is split in two halves, one filled while the other is written.
     * @param latency Optional max time before automatic flush.
     * @param at_fault Optional reaction type in case of failure.
     * @param with_source_location Whether to write the place of a logging
     * call, as "file:line"; false by default.
     */
    SinkToFile(std::string name,
               Level level,
               std::filesystem::path path,
               std::optional<ThreadInfoType> thread_info_type = {},
               std::optional<size_t> ring_capacity = {},
               std::optional<size_t> max_message_length = {},
               std::optional<size_t> buffer_size = {},
               std::optional<size_t> latency = {},
               std::optional<AtFaultReactionType> at_fault = {},
               bool with_source_location = false);

    /**
     * @brief Destroys the file sink, ensuring buffered logs are written.
     */
    ~SinkToFile() override;

    /**
     * @brief Rotates the log file.
     *
     * Closes the current file and opens a new one with the same name.
     */
    void rotate() noexcept override;

    /**
     * @brief Immediately writes buffered log messages to the file.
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
     * thread has started; the last half of the buffer is written by the
     * I/O thread of the sink.
     */
    void sync_flush() noexcept override;

    /**
     * @brief Formats the queued events in the calling thread and hands them
     * over for writing; waits for the writer only if both halves of the
     * buffer are busy.
     */
    void drain() noexcept override;

   private:
    /**
     * @brief Runs the background worker for log processing.
     */
    void run();

    /**
     * @brief Runs the writer thread: writes out the buffers handed over.
     */
    void write_loop();

    /**
     * @brief Hands the formatted data over for writing: to the writer
     * thread, then the other half of the buffer is filled next, or, without
     * one, writes it in the calling thread. Called with flush_in_progress_
     * set and data in the buffer.
     * @param wait Wait for the writer to finish the data handed over before,
     * if it is still writing; otherwise keep the data in the buffer then, and
     * the writer wakes the worker when it is done.
     * @return True if the data is handed over.
     */
    bool hand_over(bool wait) noexcept;

    /**
     * @brief Stops the writer thread, if any, once it has written all handed
     * over, and joins it.
     */
    void stop_writer() noexcept;

    /**
     * @return Number of buffers handed over to the writer thread so far.
     */
    size_t handed_count() noexcept;

    /**
     * @brief Waits until the writer thread has written the buffers up to
     * the given number.
     * @param count Number of buffers handed over, from handed_count().
     */
    void wait_written(size_t count) noexcept;

    /**
     * @brief Writes data to the file, reacting to failures as at_fault_
     * tells.
     * @param data Data to write.
     */
    void write_out(std::span<const char> data) noexcept;

    /// Outcome of a flush.
    struct FlushResult {
      /// The log file has been reopened; told by flush_events() only.
      bool reopened = false;
      /// The limit has cut the flush short. Otherwise the queue has given
      /// out all it could: it is empty, its next event is not published yet,
      /// or the events are held back.
      bool cut_short = false;
      /// Events are held back to keep the order: time until they may go
      /// out; zero if none are.
      std::chrono::nanoseconds hold_time{};
      /// Formatted data is kept in the buffer until the writer is free.
      bool kept = false;
      /// Number of events taken from the queue.
      size_t taken = 0;
    };

    /**
     * @brief Writes out queued events.
     * @param wait Wait for the thread flushing now, if any, and write out the
     * rest after it, then wait for the writer thread to write it all out;
     * otherwise leave the work to that thread.
     * @param bounded Take only the events queued before the flush started, so
     * that a producer flushing does not drain the events of others endlessly;
     * otherwise up to the capacity, enough for the worker to batch writes,
     * and the events may be held back for the order.
     * @param until_written With wait and bounded: return when the events are
     * written, not only handed over to the writer thread.
     * @return Outcome of the last flush: whether the limit has cut it short,
     * if not the worker may let more events gather before the next one; how
     * long events are held back. How many events the flushes have taken.
     */
    FlushResult internal_flush(bool wait = false,
                               bool bounded = true,
                               bool until_written = true) noexcept;

    /**
     * @brief Writes out queued events; called with flush_in_progress_ set.
     * @param limit Maximum number of events to write out.
     * @param complete Hand all the formatted data over for writing, waiting
     * for the writer if needed; otherwise what is formatted while the writer
     * is busy may be kept in the buffer for later.
     * @return What has been done.
     */
    FlushResult flush_events(size_t limit, bool complete) noexcept;

    /// Path to the log file.
    const std::filesystem::path path_;

    /// Worker thread for asynchronous logging.
    std::unique_ptr<std::thread> sink_worker_{};

    /// Buffer for storing log messages before writing to the file; with the
    /// writer thread, the half being filled.
    std::vector<char> buff_;

    /// Bytes in buff_ not handed over for writing yet; changed only under
    /// flush_in_progress_.
    size_t buffered_ = 0;

    /// Other half of the buffer, with the writer thread: written out while
    /// buff_ is filled.
    std::vector<char> spare_;

    /// Writer thread, named log:io:<sink name>; exists along with the
    /// worker.
    std::unique_ptr<std::thread> io_thread_{};

    /// Mutex for the state of the writer thread below.
    std::mutex write_mutex_{};

    /// Wakes the writer thread: data handed over, or stop.
    std::condition_variable write_cv_{};

    /// Wakes those waiting for the writer thread to finish a buffer.
    std::condition_variable written_cv_{};

    /// Data handed over to the writer thread.
    std::span<const char> job_{};

    /// Number of buffers handed over to the writer thread.
    size_t handed_ = 0;

    /// Number of buffers the writer thread has written out.
    size_t written_ = 0;

    /// The writer thread stops once it has written all handed over.
    bool stop_writer_ = false;

    /// The worker keeps data in the buffer until the writer is free: the
    /// writer wakes it then.
    bool wake_worker_ = false;

    /// Output file; unbuffered, the buffer is buff_.
    FileWriter out_{};

    /// Mutex for the worker to sleep on and to be woken up.
    std::mutex mutex_{};

    /// Condition variable for signaling the worker thread.
    std::condition_variable condvar_{};

    /// Flag indicating that the sink is shutting down.
    std::atomic_bool need_to_finalize_ = false;

    /// Request to flush: wakes the worker.
    std::atomic_bool need_to_flush_ = false;

    /// Flag indicating that a log file rotation is needed.
    std::atomic_bool need_to_rotate_ = false;

    /// Latency deadline: the worker hands the buffer over by then at the
    /// latest, earlier if needed, and holds no events back for the order
    /// past it. Moved latency ahead whenever a flush fills its buffer, finds
    /// nothing more to take, or finds the deadline passed.
    std::atomic<std::chrono::steady_clock::time_point> flush_deadline_ =
        std::chrono::steady_clock::time_point();

    /// Flag to prevent concurrent flushing operations.
    std::atomic_flag flush_in_progress_{};
    /// Number of flushes started; changed only under flush_in_progress_.
    std::atomic_size_t flushes_started_ = 0;
    /// Number of the last finished flush; changed only under
    /// flush_in_progress_.
    std::atomic_size_t flushes_done_ = 0;

    /// Second of the last formatted date, kept between flushes
    int64_t cached_sec_ = -1;
    /// "YY.MM.DD HH:MM:SS" of that second
    std::array<char, 17> cached_datetime_{};
  };

}  // namespace soralog

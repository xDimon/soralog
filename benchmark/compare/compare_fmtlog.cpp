/**
 * Copyright Soramitsu Co., 2021-2023
 * Copyright Quadrivium Co., 2023
 * All Rights Reserved
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file compare_fmtlog.cpp
 * @brief fmtlog under the comparison load: a queue per producer thread,
 * blocking when full (FMTLOG_BLOCK=1), drained by one polling thread for the
 * whole process, which formats and writes.
 *
 * fmtlog leaves the polling to the application and allows one poll at a
 * time. The polling thread here does what fmtlog's startPollingThread() does,
 * sleeping for what is left of the interval after each poll, but its polls
 * are serialized with the flushes of the targets, which poll themselves.
 * Stopping and starting fmtlog's own polling thread around each flush
 * instead lost the last messages of a writer now and then, in runs after
 * the first in a process.
 *
 * On macOS fmtlog takes the thread id with the Linux system call number,
 * which means another call there: the id is only shown by "{t}", which the
 * line layout here does not use.
 */

#include <atomic>
#include <chrono>
// The fmt bundled with fmtlog (11.1.3) calls malloc and free without
// including their header, which recent libc++ does not pull in otherwise
#include <cstdlib>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include <fmtlog.h>

#include "compare_runner.hpp"

namespace {

  // The idle sleep of the polling thread: that of quill's backend (500 us
  // by default); under load a poll takes longer and the thread does not
  // sleep
  constexpr auto kPollInterval = std::chrono::microseconds(500);

  /// Waits until fmtlog's clock has moved past its current reading. A poll
  /// handles only the messages stamped before the moment it starts, and the
  /// clock may be coarse (1 us on macOS): this makes every message logged
  /// before the call older than the next poll.
  void waitForClockTick() {
    const auto start = fmtlogWrapper<>::impl.tscns.rdtsc();
    while (fmtlogWrapper<>::impl.tscns.rdtsc() <= start) {
    }
  }

  /// The polling thread of the process and the lock of every poll.
  class Poller {
   public:
    Poller() : thread_([this] { run(); }) {}

    Poller(const Poller &) = delete;
    Poller &operator=(const Poller &) = delete;

    ~Poller() {
      stop_.store(true, std::memory_order_relaxed);
      thread_.join();
    }

    /// Writes and flushes everything logged before the call.
    void flush() {
      std::lock_guard lock(mutex);
      waitForClockTick();
      fmtlog::poll(true);
    }

    std::mutex mutex;

   private:
    void run() {
      while (not stop_.load(std::memory_order_relaxed)) {
        const auto start = std::chrono::steady_clock::now();
        {
          std::lock_guard lock(mutex);
          fmtlog::poll(false);
        }
        const auto spent = std::chrono::steady_clock::now() - start;
        if (spent < kPollInterval) {
          std::this_thread::sleep_for(kPollInterval - spent);
        }
      }
    }

    std::atomic_bool stop_{false};
    std::thread thread_;
  };

  struct FmtlogTarget {
    FmtlogTarget(const bench::compare::Options &opt, Poller &poller)
        : poller_(poller) {
      std::lock_guard lock(poller_.mutex);
      fmtlog::setLogFile(opt.sink_path.c_str(), true);
      // Same line layout as soralog's file sink
      fmtlog::setHeaderPattern(
          "{C}.{m}.{d} {H}:{M}:{S}.{f}  {l:<8}  benchmark  ");
      fmtlog::setFlushDelay(static_cast<int64_t>(opt.latency_ms) * 1'000'000);
      if (opt.buffer_size) {
        fmtlog::setFlushBufSize(static_cast<uint32_t>(*opt.buffer_size));
      }
    }

    FmtlogTarget(const FmtlogTarget &) = delete;
    FmtlogTarget &operator=(const FmtlogTarget &) = delete;

    ~FmtlogTarget() {
      poller_.flush();
      std::lock_guard lock(poller_.mutex);
      fmtlog::closeLogFile();
    }

    void push(std::string_view message) {
      logi("{}", message);
    }

    void flush() {
      poller_.flush();
    }

    Poller &poller_;
  };

}  // namespace

int main(int argc, char **argv) {
  const auto opt = bench::compare::parse(argc, argv);
  Poller poller;
  const std::string
      settings = "queue per producer " + std::to_string(FMTLOG_QUEUE_SIZE)
               + " B (compile-time), blocking (FMTLOG_BLOCK=1); one polling "
                 "thread formats and writes, polling every "
               + std::to_string(kPollInterval.count())
               + " us when idle; flush delay " + std::to_string(opt.latency_ms)
               + " ms; flush buffer "
               + (opt.buffer_size ? std::to_string(*opt.buffer_size) + " B"
                                  : "default")
               + "; --capacity and --message-length not applicable";
  return bench::compare::run(opt, "fmtlog", FMTLOG_VERSION, settings, [&] {
    return std::make_unique<FmtlogTarget>(opt, poller);
  });
}

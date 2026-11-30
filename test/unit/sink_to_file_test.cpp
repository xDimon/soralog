/**
 * Copyright Soramitsu Co., 2021-2023
 * Copyright Quadrivium Co., 2023
 * All Rights Reserved
 * SPDX-License-Identifier: Apache-2.0
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <random>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "soralog/impl/sink_to_file.hpp"

#ifdef _WIN32
// After soralog headers: windows.h defines macros named like Level values
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#undef ERROR
#undef IGNORE
#else
#include <fcntl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
#if __has_include(<sysexits.h>)
#include <sysexits.h>
#endif
#endif

using namespace soralog;
using namespace testing;
using namespace std::chrono_literals;

/**
 * @class SinkToFileTest
 * @brief Test fixture for testing logging to a file using SinkToFile.
 *
 * This fixture sets up a temporary file for logging and provides
 * a helper FakeLogger class to interact with the sink.
 */
class SinkToFileTest : public ::testing::Test {
 public:
  /**
   * @class FakeLogger
   * @brief A simple logger wrapper around SinkToFile for testing.
   *
   * This mock logger directly writes debug messages to the SinkToFile instance.
   */
  struct FakeLogger {
    explicit FakeLogger(std::shared_ptr<SinkToFile> sink)
        : sink_(std::move(sink)) {}

    /**
     * @brief Logs a debug message.
     * @tparam Args Variadic template for message arguments.
     * @param format The format string.
     * @param args The arguments for the format string.
     */
    template <typename... Args>
    void debug(std::string_view format, const Args &...args) {
      sink_->push("logger", Level::DEBUG, format, args...);
    }

    /**
     * @brief Flushes the sink, ensuring all messages are written to the file.
     */
    void flush() {
      sink_->flush();
    }

   private:
    std::shared_ptr<SinkToFile> sink_;
  };

  /**
   * @brief Sets up the test environment by creating a temporary log file.
   *
   * The file gets a random name to be unique and is created empty to ensure
   * the path is writable.
   */
  void SetUp() override {
    std::random_device random;
    path_ = std::filesystem::temp_directory_path()
          / ("soralog_test_" + std::to_string(random()) + "_"
             + std::to_string(random()));
    if (not std::ofstream(path_)) {
      FAIL() << "Can't create output file for test";
    }
  }

  /**
   * @brief Cleans up the test environment by removing the temporary log file.
   *
   * The sink goes first: Windows doesn't remove a file which is open.
   */
  void TearDown() override {
    sink_.reset();
    std::error_code ec;
    std::filesystem::remove(path_, ec);
  }

  /**
   * @brief Creates a FakeLogger instance with a SinkToFile backend.
   * @param latency The latency for the sink (controls delayed writes).
   * @param capacity The capacity of the event queue.
   * @return A shared pointer to a FakeLogger instance.
   */
  std::shared_ptr<FakeLogger> createLogger(std::chrono::milliseconds latency,
                                           size_t capacity = 4) {
    sink_ = std::make_shared<SinkToFile>(
        "file",
        Level::TRACE,
        path_,
        Sink::ThreadInfoType::NONE,  // Ignore thread info in logs
        capacity,                    // Capacity, events
        64,                          // Max message length: 64 bytes
        16384,                       // Buffer size: 16 KB
        latency.count());            // Log flush latency
    return std::make_shared<FakeLogger>(sink_);
  }

 protected:
  std::filesystem::path path_;
  std::shared_ptr<SinkToFile> sink_;
};

/**
 * @test Logging
 * @brief Tests the logging behavior of SinkToFile under different delays.
 *
 * @given A logger writing to a file sink with a specified latency.
 * @when Multiple messages are logged with varying delays.
 * @then The messages are written to the file and can be flushed manually.
 */
TEST_F(SinkToFileTest, Logging) {
  auto logger = createLogger(20ms);  // Create a logger with 20ms flush latency
  auto delay = 1ms;                  // Base delay between log messages
  int count = 100;                   // Number of messages per round

  // Logging in multiple rounds with varying delays
  for (int round = 1; round <= 3; ++round) {
    for (int i = 1; i <= count; ++i) {
      logger->debug("round: {}, message: {}, delay: {}ms",
                    round,
                    i,
                    abs(i - (count / 2)));
      std::this_thread::sleep_for(delay * abs(i - (count / 2)));
    }
  }

  // Ensure all buffered logs are written to the file
  logger->flush();
}

/**
 * @test Rotating
 * @brief Tests reopening of the log file by rotate().
 *
 * @given A logger writing to a file sink with zero latency.
 * @when The log file is renamed and the sink is rotated.
 * @then The next message goes to a new file at the original path, and the
 *       renamed file stays.
 */
TEST_F(SinkToFileTest, Rotating) {
  std::filesystem::path path_to_old_file = path_.string() + ".old";

  // ASSERT_TRUE(not std::filesystem::exists(path_));
  ASSERT_TRUE(not std::filesystem::exists(path_to_old_file));

  auto logger = createLogger(0ms);  // Create a logger with zero flush latency

  logger->debug("Message to log-file #1");
  logger->flush();

  ASSERT_TRUE(std::filesystem::exists(path_));
  ASSERT_TRUE(not std::filesystem::exists(path_to_old_file));

  std::filesystem::rename(path_, path_to_old_file);
  sink_->rotate();

  logger->debug("Message to log-file #2");
  logger->flush();

  ASSERT_TRUE(std::filesystem::exists(path_));
  ASSERT_TRUE(std::filesystem::exists(path_to_old_file));

  std::filesystem::remove(path_);
  std::filesystem::remove(path_to_old_file);
}

namespace {
  /// @brief Counts lines in the file
  /// @brief Lines in the file as long as it is when called: another thread
  /// may still be logging into it, faster than it can be read to the end
  size_t countLines(const std::filesystem::path &path) {
    std::error_code error;
    auto left = std::filesystem::file_size(path, error);
    if (error) {
      return 0;
    }
    std::ifstream in(path, std::ios::binary);
    std::array<char, 1 << 16> chunk{};
    size_t lines = 0;
    while (left > 0) {
      const auto want = std::min<uintmax_t>(left, chunk.size());
      in.read(chunk.data(), static_cast<std::streamsize>(want));
      const auto got = static_cast<size_t>(in.gcount());
      if (got == 0) {
        break;
      }
      lines += static_cast<size_t>(std::count(
          chunk.begin(), chunk.begin() + static_cast<ptrdiff_t>(got), '\n'));
      left -= got;
    }
    return lines;
  }

  /// @brief CPU time consumed by the whole process
  std::chrono::microseconds processCpuTime() {
#ifdef _WIN32
    FILETIME creation{}, exited{}, kernel{}, user{};
    GetProcessTimes(GetCurrentProcess(), &creation, &exited, &kernel, &user);
    // FILETIME counts 100-nanosecond intervals
    auto to_us = [](const FILETIME &time) {
      return std::chrono::microseconds(
          ((static_cast<uint64_t>(time.dwHighDateTime) << 32)
           | time.dwLowDateTime)
          / 10);
    };
    return to_us(kernel) + to_us(user);
#else
    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    return std::chrono::seconds(usage.ru_utime.tv_sec + usage.ru_stime.tv_sec)
         + std::chrono::microseconds(usage.ru_utime.tv_usec
                                     + usage.ru_stime.tv_usec);
#endif
  }
}  // namespace

/**
 * @test FlushWritesAllEvents
 * @brief Tests that a single flush drains the whole event buffer.
 *
 * @given A file sink with large latency, so the worker does not interfere.
 * @when More events than the buffer capacity are logged, then flushed.
 * @then Every event is written to the file.
 */
TEST_F(SinkToFileTest, FlushWritesAllEvents) {
  auto logger = createLogger(1000ms);  // Capacity of buffer is 4 events
  const size_t count = 10;

  for (size_t i = 1; i <= count; ++i) {
    logger->debug("message #{}", i);
  }
  logger->flush();

  EXPECT_EQ(countLines(path_), count);
}

/**
 * @test IdleWorkerDoesNotSpin
 * @brief Tests that the worker thread of an idle sink sleeps.
 *
 * @given A file sink with small latency and nothing to log.
 * @when Time passes.
 * @then The process consumes almost no CPU time.
 */
TEST_F(SinkToFileTest, IdleWorkerDoesNotSpin) {
  auto logger = createLogger(10ms);
  std::this_thread::sleep_for(50ms);  // Let the worker start

  auto wall = 500ms;
  auto before = processCpuTime();
  std::this_thread::sleep_for(wall);
  auto spent = processCpuTime() - before;

  EXPECT_LT(spent, wall / 5);
}

/**
 * @test WorkerWritesByDeadline
 * @brief Tests that the worker writes steadily logged events out by the
 * latency deadline, without flush(), while it gathers them into batches.
 *
 * @given A file sink with a queue which the load does not fill.
 * @when Events are logged steadily for a while, then logging stops.
 * @then The file never lags behind the logging by more than a few latencies,
 *       and gets every event shortly after logging stops.
 */
TEST_F(SinkToFileTest, WorkerWritesByDeadline) {
  using Clock = std::chrono::steady_clock;
  const auto latency = 20ms;
  auto logger = createLogger(latency, 1024);
  // Well above the latency to bear a loaded machine, yet well below the time
  // an event would wait if the worker kept it back until logging stops
  const auto allowed = latency * 5;
  const auto duration = 400ms;

  // Moments of logging and the number of events logged by each
  std::vector<std::pair<Clock::time_point, size_t>> logged;
  size_t count = 0;
  size_t worst_lag = 0;  // Most events due in the file but missing there
  const auto start = Clock::now();
  auto next_check = start + allowed;
  while (Clock::now() - start < duration) {
    logger->debug("message #{}", ++count);
    logged.emplace_back(Clock::now(), count);
    std::this_thread::sleep_for(50us);

    const auto now = Clock::now();
    if (now >= next_check) {
      // Read the file first: events due are those logged before the check
      const auto written = countLines(path_);
      const auto due_by = now - allowed;
      auto it = std::upper_bound(logged.begin(),
                                 logged.end(),
                                 due_by,
                                 [](Clock::time_point time, const auto &item) {
                                   return time < item.first;
                                 });
      const size_t due = it == logged.begin() ? 0 : std::prev(it)->second;
      worst_lag = std::max(worst_lag, due > written ? due - written : 0);
      next_check = now + 10ms;
    }
  }
  EXPECT_EQ(worst_lag, 0u);

  std::this_thread::sleep_for(allowed);
  EXPECT_EQ(countLines(path_), count);
}

/**
 * @test FlushDoesNotWaitForBatch
 * @brief Tests that flush() writes the queued events out at once while the
 * worker is gathering a batch.
 *
 * @given A file sink with large latency, and another thread logging steadily.
 * @when flush() is called.
 * @then It returns soon, and the events logged before it are in the file.
 */
TEST_F(SinkToFileTest, FlushDoesNotWaitForBatch) {
  using Clock = std::chrono::steady_clock;
  const auto latency = 1000ms;
  auto logger = createLogger(latency, 1024);

  std::atomic_size_t count = 0;
  std::atomic_bool stop = false;
  std::thread writer([&] {
    while (not stop.load(std::memory_order_relaxed)) {
      // Short bursts: events keep coming, too few to fill a batch at once
      for (int i = 0; i < 10; ++i) {
        logger->debug("message #{}", count.load() + 1);
        count.fetch_add(1);
      }
      std::this_thread::sleep_for(10us);
    }
  });
  std::this_thread::sleep_for(50ms);  // Let the worker settle into batching

  for (int round = 0; round < 5; ++round) {
    const size_t logged = count.load();
    const auto start = Clock::now();
    logger->flush();
    const auto spent = Clock::now() - start;
    EXPECT_GE(countLines(path_), logged);
    EXPECT_LT(spent, latency / 4);
    std::this_thread::sleep_for(10ms);
  }

  stop.store(true, std::memory_order_relaxed);
  writer.join();
}

namespace {
  /// A line of the tests below: time in microseconds, thread and number of
  /// the event, from the message "t<thread> n<number>"
  struct Line {
    int64_t time;
    size_t thread;
    size_t seq;
  };

  /// Reads the lines of the tests below; other lines are skipped.
  std::vector<Line> readLines(const std::filesystem::path &path) {
    std::vector<Line> lines;
    std::ifstream in(path);
    std::string text;
    while (std::getline(in, text)) {
      int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
      long usec = 0;
      Line line{};
      if (std::sscanf(text.c_str(),
                      "%d.%d.%d %d:%d:%d.%ld",
                      &year,
                      &month,
                      &day,
                      &hour,
                      &minute,
                      &second,
                      &usec)
              != 7
          or std::sscanf(text.c_str() + text.rfind("  ") + 2,
                         "t%zu n%zu",
                         &line.thread,
                         &line.seq)
                 != 2) {
        continue;
      }
      // Ordered as the moments are, not the exact count of microseconds
      const int64_t days = (year * 12 + month) * 31 + day;
      line.time = ((days * 24 + hour) * 60 + minute) * 60'000'000LL
                + second * 1'000'000LL + usec;
      lines.push_back(line);
    }
    return lines;
  }

  /// Checks that the events of every thread are in the order they were
  /// logged, none missing.
  void expectOrderOfThreads(const std::vector<Line> &lines,
                            size_t threads,
                            size_t per_thread) {
    std::vector<size_t> next(threads, 0);
    for (const auto &line : lines) {
      ASSERT_LT(line.thread, threads);
      EXPECT_EQ(line.seq, next[line.thread]) << "thread " << line.thread;
      next[line.thread] = line.seq + 1;
    }
    for (size_t t = 0; t < threads; ++t) {
      EXPECT_EQ(next[t], per_thread) << "thread " << t;
    }
  }

  /// Argument whose formatting waits until it is let go: the thread logging
  /// it stays between claiming a slot and publishing it
  struct Gate {
    std::atomic_bool *entered;
    std::atomic_bool *open;
  };
}  // namespace

template <>
struct fmt::formatter<Gate> : fmt::formatter<std::string_view> {
  auto format(const Gate &gate, fmt::format_context &ctx) const {
    gate.entered->store(true);
    while (not gate.open->load()) {
      std::this_thread::sleep_for(1ms);
    }
    return fmt::formatter<std::string_view>::format("gate", ctx);
  }
};

/**
 * @test KeepsOrderOfThreads
 * @brief Tests the order of events logged by several threads.
 *
 * @given A file sink whose worker sleeps while the threads log.
 * @when Several threads log events, then the sink is flushed.
 * @then The events of every thread are in the order they were logged; with
 *       a ring per thread, all events are in the order of their time.
 */
TEST_F(SinkToFileTest, KeepsOrderOfThreads) {
  constexpr size_t kThreads = 4;
  constexpr size_t kEvents = 500;
  // The queue of a thread is not filled enough to wake the worker early
  auto logger = createLogger(1000ms, 1024);
  std::this_thread::sleep_for(50ms);  // Let the worker fall asleep

  std::vector<std::thread> threads;
  for (size_t t = 0; t < kThreads; ++t) {
    threads.emplace_back([&logger, t] {
      for (size_t seq = 0; seq < kEvents; ++seq) {
        logger->debug("t{} n{}", t, seq);
      }
    });
  }
  for (auto &thread : threads) {
    thread.join();
  }
  logger->flush();

  const auto lines = readLines(path_);
  ASSERT_EQ(lines.size(), kThreads * kEvents);
  expectOrderOfThreads(lines, kThreads, kEvents);
#if SORALOG_RING_PER_THREAD
  for (size_t i = 1; i < lines.size(); ++i) {
    EXPECT_LE(lines[i - 1].time, lines[i].time) << "line " << i;
  }
#endif
}

/**
 * @test LogsAfterThreadExit
 * @brief Tests events of a thread that has exited before they are written.
 *
 * @given A file sink and a thread that has logged events and exited.
 * @when Another thread logs events, then the sink is flushed.
 * @then All events are written, those of the first thread first.
 */
TEST_F(SinkToFileTest, LogsAfterThreadExit) {
  constexpr size_t kEvents = 50;
  auto logger = createLogger(1000ms, 64);
  for (size_t t = 0; t < 2; ++t) {
    std::thread([&logger, t] {
      for (size_t seq = 0; seq < kEvents; ++seq) {
        logger->debug("t{} n{}", t, seq);
      }
    }).join();
  }
  logger->flush();

  const auto lines = readLines(path_);
  ASSERT_EQ(lines.size(), 2 * kEvents);
  for (size_t i = 0; i < lines.size(); ++i) {
    EXPECT_EQ(lines[i].thread, i < kEvents ? 0u : 1u) << "line " << i;
  }
  expectOrderOfThreads(lines, 2, kEvents);
}

/**
 * @test ManyThreads
 * @brief Tests more threads logging at once than a sink has rings.
 *
 * @given A file sink with a small queue and short latency.
 * @when Many threads log many events at once.
 * @then All events are written, those of every thread in order.
 */
TEST_F(SinkToFileTest, ManyThreads) {
  constexpr size_t kThreads = 20;
  constexpr size_t kEvents = 2000;
  auto logger = createLogger(10ms, 64);
  std::vector<std::thread> threads;
  for (size_t t = 0; t < kThreads; ++t) {
    threads.emplace_back([&logger, t] {
      for (size_t seq = 0; seq < kEvents; ++seq) {
        logger->debug("t{} n{}", t, seq);
      }
    });
  }
  for (auto &thread : threads) {
    thread.join();
  }
  logger->flush();

  const auto lines = readLines(path_);
  ASSERT_EQ(lines.size(), kThreads * kEvents);
  expectOrderOfThreads(lines, kThreads, kEvents);
}

/**
 * @test StuckProducer
 * @brief Tests a thread stuck between claiming a slot and publishing it.
 *
 * @given A file sink and a thread stuck while its event is being built,
 *       after another event has been logged.
 * @when flush() is called, and, with a ring per thread, more events are
 *       logged meanwhile.
 * @then flush() returns at once with the published event written; with a
 *       ring per thread, events logged later go out by the deadline without
 *       the worker spinning; the stuck event is written once it is built.
 */
TEST_F(SinkToFileTest, StuckProducer) {
  using Clock = std::chrono::steady_clock;
  const auto latency = 20ms;
  auto logger = createLogger(latency, 64);
  std::atomic_bool entered = false;
  std::atomic_bool open = false;
  size_t count = 0;

  logger->debug("t{} n{}", 0, count++);
  std::thread stuck([&] {
    sink_->push("logger", Level::DEBUG, "t1 n0 {}", Gate{&entered, &open});
  });
  while (not entered.load()) {
    std::this_thread::sleep_for(1ms);
  }

  const auto start = Clock::now();
  logger->flush();
  EXPECT_LT(Clock::now() - start, latency * 5);
  EXPECT_EQ(countLines(path_), count);

#if SORALOG_RING_PER_THREAD
  // Not held back for the stuck thread longer than the deadline
  logger->debug("t{} n{}", 0, count++);
  const auto logged = Clock::now();
  while (countLines(path_) < count and Clock::now() - logged < 1s) {
    std::this_thread::sleep_for(1ms);
  }
  EXPECT_EQ(countLines(path_), count);
  EXPECT_LT(Clock::now() - logged, latency * 5);

  // Events keep coming while the thread is stuck: the worker sleeps
  const auto wall = 300ms;
  const auto cpu_before = processCpuTime();
  const auto began = Clock::now();
  while (Clock::now() - began < wall) {
    logger->debug("t{} n{}", 0, count++);
    std::this_thread::sleep_for(2ms);
  }
  EXPECT_LT(processCpuTime() - cpu_before, wall / 5);
#endif

  open.store(true);
  stuck.join();
  logger->flush();
  const auto lines = readLines(path_);
  ASSERT_EQ(lines.size(), count + 1);
  std::vector<Line> main_thread;
  std::copy_if(lines.begin(),
               lines.end(),
               std::back_inserter(main_thread),
               [](const Line &line) { return line.thread == 0; });
  expectOrderOfThreads(main_thread, 1, count);
}

/**
 * @test StopWritesEverything
 * @brief Tests that a sink destroyed without flush() writes all events.
 *
 * @given A file sink with large latency and events logged by threads that
 *       have exited.
 * @when The sink is destroyed.
 * @then All events are in the file, those of every thread in order.
 */
TEST_F(SinkToFileTest, StopWritesEverything) {
  constexpr size_t kThreads = 4;
  constexpr size_t kEvents = 200;
  auto logger = createLogger(1000ms, 64);
  std::vector<std::thread> threads;
  for (size_t t = 0; t < kThreads; ++t) {
    threads.emplace_back([&logger, t] {
      for (size_t seq = 0; seq < kEvents; ++seq) {
        logger->debug("t{} n{}", t, seq);
      }
    });
  }
  for (auto &thread : threads) {
    thread.join();
  }
  logger.reset();
  sink_.reset();

  const auto lines = readLines(path_);
  ASSERT_EQ(lines.size(), kThreads * kEvents);
  expectOrderOfThreads(lines, kThreads, kEvents);
}

/**
 * @test ThreadOutlivesSink
 * @brief Tests a thread that logs into another sink after its first sink
 * is destroyed, then exits.
 *
 * @given A thread that has logged into a sink, and the sink destroyed.
 * @when The thread logs into another sink and exits.
 * @then The event is written to the other sink.
 */
TEST_F(SinkToFileTest, ThreadOutlivesSink) {
  const std::filesystem::path other_path = path_.string() + ".other";
  std::mutex mutex;
  std::condition_variable condvar;
  int step = 0;
  auto wait_for = [&](int value) {
    std::unique_lock lock(mutex);
    condvar.wait(lock, [&] { return step >= value; });
  };
  auto go = [&](int value) {
    std::scoped_lock lock(mutex);
    step = value;
    condvar.notify_all();
  };

  auto logger = createLogger(1000ms, 64);
  std::shared_ptr<SinkToFile> other;
  std::thread thread([&] {
    logger->debug("t{} n{}", 0, 0);
    go(1);
    wait_for(2);
    other->push("logger", Level::DEBUG, "t{} n{}", 0, 1);
  });
  wait_for(1);
  logger.reset();
  sink_.reset();
  other = std::make_shared<SinkToFile>("other",
                                       Level::TRACE,
                                       other_path,
                                       Sink::ThreadInfoType::NONE,
                                       64,
                                       64,
                                       16384,
                                       1000);
  go(2);
  thread.join();
  other->flush();

  EXPECT_EQ(countLines(path_), 1u);
  const auto lines = readLines(other_path);
  ASSERT_EQ(lines.size(), 1u);
  EXPECT_EQ(lines[0].seq, 1u);
  other.reset();
  std::error_code ec;
  std::filesystem::remove(other_path, ec);
}

/**
 * @test BufferSmallerThanLine
 * @brief Tests a buffer size set below the length of one line.
 *
 * @given A file sink at zero latency with the buffer size set below the
 *       length of one line.
 * @when Events with messages longer than allowed are logged.
 * @then Every event is written as a whole line, its message cut to the
 *       maximum length.
 */
TEST_F(SinkToFileTest, BufferSmallerThanLine) {
  constexpr size_t kEvents = 20;
  constexpr size_t kMessageLength = 8;
  sink_ = std::make_shared<SinkToFile>(
      "file",
      Level::TRACE,
      path_,
      Sink::ThreadInfoType::ID,  // The longest line prefix
      4,                         // Capacity, events
      kMessageLength,            // Max message length
      1,                         // Buffer size: less than a line
      0);                        // Zero latency: written at each push
  for (size_t seq = 0; seq < kEvents; ++seq) {
    sink_->push("logger", Level::DEBUG, "t0 n{} and more", seq);
  }
  sink_->flush();

  std::ifstream in(path_);
  std::string line;
  size_t seq = 0;
  while (std::getline(in, line)) {
    const auto message = "t0 n" + std::to_string(seq) + " and more";
    EXPECT_EQ(line.substr(line.rfind("  ") + 2),
              message.substr(0, kMessageLength))
        << "line " << seq;
    ++seq;
  }
  EXPECT_EQ(seq, kEvents);
}

#ifndef _WIN32
namespace {
  /// Reader of a FIFO in place of the log file: while it is paused, the pipe
  /// fills up and write() of the sink blocks, as on a slow disk. What it
  /// reads is copied to a regular file.
  class PipeReader {
   public:
    PipeReader(std::filesystem::path path, bool paused)
        : path_(std::move(path)),
          copy_(path_.string() + ".copy"),
          paused_(paused) {
      std::error_code ec;
      std::filesystem::remove(path_, ec);
      if (::mkfifo(path_.c_str(), 0600) != 0) {
        ADD_FAILURE() << "Can't make FIFO " << path_;
        return;
      }
      thread_ = std::thread([this] { run(); });
    }

    PipeReader(const PipeReader &) = delete;
    PipeReader &operator=(const PipeReader &) = delete;

    /// Reads until all writers have closed the pipe
    ~PipeReader() {
      resume();
      if (thread_.joinable()) {
        thread_.join();
      }
      std::error_code ec;
      std::filesystem::remove(copy_, ec);
    }

    void resume() {
      std::scoped_lock lock(mutex_);
      paused_ = false;
      condvar_.notify_all();
    }

    /// Waits until all writers have closed the pipe
    void join() {
      resume();
      if (thread_.joinable()) {
        thread_.join();
      }
    }

    /// Bytes read so far
    size_t bytes() {
      std::scoped_lock lock(mutex_);
      return bytes_;
    }

    /// Copy of what is read
    const std::filesystem::path &copy() const {
      return copy_;
    }

   private:
    void run() {
      // Blocks until the sink opens the pipe for writing
      const int fd = ::open(path_.c_str(), O_RDONLY | O_CLOEXEC);
      if (fd == -1) {
        return;
      }
      std::ofstream out(copy_, std::ios::binary);
      std::array<char, 4096> chunk{};
      while (true) {
        {
          std::unique_lock lock(mutex_);
          condvar_.wait(lock, [this] { return not paused_; });
        }
        const auto got = ::read(fd, chunk.data(), chunk.size());
        if (got < 0 and errno == EINTR) {
          continue;
        }
        if (got <= 0) {
          break;
        }
        std::scoped_lock lock(mutex_);
        out.write(chunk.data(), got);
        out.flush();
        bytes_ += static_cast<size_t>(got);
      }
      ::close(fd);
    }

    std::filesystem::path path_;
    std::filesystem::path copy_;
    std::mutex mutex_;
    std::condition_variable condvar_;
    bool paused_;
    size_t bytes_ = 0;
    std::thread thread_;
  };

  /// Pads a message, so that a few thousand lines are more than a pipe holds
  constexpr std::string_view kPadding =
      "........................................";

  /// Waits until the flag is set, at most for the time given
  bool waitFor(const std::atomic_bool &flag, std::chrono::milliseconds time) {
    const auto until = std::chrono::steady_clock::now() + time;
    while (not flag.load() and std::chrono::steady_clock::now() < until) {
      std::this_thread::sleep_for(1ms);
    }
    return flag.load();
  }
}  // namespace

/**
 * @test SlowWriteDoesNotBlockLogging
 * @brief Tests that logging goes on while the file is not written to.
 *
 * @given A file sink whose write() is blocked, with a queue much smaller
 *       than half of its buffer.
 * @when Many more events than the queue holds are logged.
 * @then Logging is not blocked; once the file takes the data, every event is
 *       written, in order.
 */
TEST_F(SinkToFileTest, SlowWriteDoesNotBlockLogging) {
  constexpr size_t kEvents = 10000;  // About 1 MB: more than any pipe holds
  PipeReader reader(path_, true);
  auto sink = std::make_shared<SinkToFile>("file",
                                           Level::TRACE,
                                           path_,
                                           Sink::ThreadInfoType::NONE,
                                           256,      // Events in the queue
                                           64,       // Message length
                                           4 << 20,  // Buffer, two halves
                                           20);      // Latency, ms

  std::atomic_bool logged = false;
  std::thread producer([&] {
    for (size_t seq = 0; seq < kEvents; ++seq) {
      sink->push("logger", Level::DEBUG, "t{} n{} {}", 0, seq, kPadding);
    }
    logged.store(true);
  });
  EXPECT_TRUE(waitFor(logged, 5s)) << "logging blocked by the slow write";
  EXPECT_EQ(reader.bytes(), 0u);

  reader.resume();
  producer.join();
  sink->flush();
  sink.reset();
  reader.join();

  const auto lines = readLines(reader.copy());
  EXPECT_EQ(lines.size(), kEvents);
  expectOrderOfThreads(lines, 1, kEvents);
}

/**
 * @test FlushWaitsForSlowWrite
 * @brief Tests that flush() returns only when the events are written.
 *
 * @given A file sink whose write() is blocked, with events logged.
 * @when flush() is called, and later the file takes the data.
 * @then flush() does not return while the file is blocked; it returns once
 *       the file takes the data, with every event written.
 */
TEST_F(SinkToFileTest, FlushWaitsForSlowWrite) {
  constexpr size_t kEvents = 1000;  // About 100 KB: more than a pipe holds
  PipeReader reader(path_, true);
  auto sink = std::make_shared<SinkToFile>("file",
                                           Level::TRACE,
                                           path_,
                                           Sink::ThreadInfoType::NONE,
                                           2048,
                                           64,
                                           4 << 20,
                                           1000);
  for (size_t seq = 0; seq < kEvents; ++seq) {
    sink->push("logger", Level::DEBUG, "t{} n{} {}", 0, seq, kPadding);
  }

  std::atomic_bool flushed = false;
  std::thread flusher([&] {
    sink->flush();
    flushed.store(true);
  });
  EXPECT_FALSE(waitFor(flushed, 200ms)) << "flush() returned unwritten";

  reader.resume();
  EXPECT_TRUE(waitFor(flushed, 5s));
  flusher.join();
  // Everything is in the pipe or read already: the reader gets it all
  const auto until = std::chrono::steady_clock::now() + 5s;
  while (countLines(reader.copy()) < kEvents
         and std::chrono::steady_clock::now() < until) {
    std::this_thread::sleep_for(1ms);
  }
  EXPECT_EQ(countLines(reader.copy()), kEvents);

  sink.reset();
  reader.join();
  const auto lines = readLines(reader.copy());
  EXPECT_EQ(lines.size(), kEvents);
  expectOrderOfThreads(lines, 1, kEvents);
}

/**
 * @test StopWhileWriting
 * @brief Tests that a sink destroyed while its file is blocked writes all.
 *
 * @given A file sink whose write() is blocked, with events being written,
 *       formatted and kept, and queued.
 * @when The sink is destroyed, and later the file takes the data.
 * @then Destruction waits for the file; every event is written, in order.
 */
TEST_F(SinkToFileTest, StopWhileWriting) {
  PipeReader reader(path_, true);
  auto sink = std::make_shared<SinkToFile>("file",
                                           Level::TRACE,
                                           path_,
                                           Sink::ThreadInfoType::NONE,
                                           2048,
                                           64,
                                           4 << 20,
                                           20);
  size_t count = 0;
  auto log = [&](size_t events) {
    for (size_t i = 0; i < events; ++i) {
      sink->push("logger", Level::DEBUG, "t{} n{} {}", 0, count++, kPadding);
    }
  };
  log(1000);  // More than the pipe holds: write() blocks
  std::this_thread::sleep_for(100ms);
  log(500);  // Formatted by the deadline while the write is blocked
  std::this_thread::sleep_for(100ms);
  log(300);  // Queued

  std::atomic_bool stopped = false;
  std::thread stopper([&] {
    sink.reset();
    stopped.store(true);
  });
  EXPECT_FALSE(waitFor(stopped, 200ms)) << "stopped with events unwritten";

  reader.resume();
  EXPECT_TRUE(waitFor(stopped, 5s));
  stopper.join();
  reader.join();
  const auto lines = readLines(reader.copy());
  EXPECT_EQ(lines.size(), count);
  expectOrderOfThreads(lines, 1, count);
}

/**
 * @test RotateWhileWriting
 * @brief Tests rotation while the file open before is blocked.
 *
 * @given A file sink whose write() is blocked, and the file renamed.
 * @when The sink is rotated, events are logged, the old file takes the data,
 *       then more events are logged and flushed.
 * @then Events logged before rotation are in the old file, those logged
 *       after the new file appears are in it; every event is written once,
 *       in order.
 */
TEST_F(SinkToFileTest, RotateWhileWriting) {
  const std::filesystem::path old_path = path_.string() + ".old";
  PipeReader reader(path_, true);
  auto sink = std::make_shared<SinkToFile>("file",
                                           Level::TRACE,
                                           path_,
                                           Sink::ThreadInfoType::NONE,
                                           2048,
                                           64,
                                           4 << 20,
                                           20);
  size_t count = 0;
  auto log = [&](size_t events) {
    for (size_t i = 0; i < events; ++i) {
      sink->push("logger", Level::DEBUG, "t{} n{} {}", 0, count++, kPadding);
    }
  };
  log(1000);  // More than the pipe holds: write() blocks
  const size_t before = count;
  std::this_thread::sleep_for(100ms);

  std::filesystem::rename(path_, old_path);
  sink->rotate();
  std::this_thread::sleep_for(50ms);
  log(200);  // To either file
  EXPECT_FALSE(std::filesystem::exists(path_)) << "reopened while writing";

  reader.resume();
  const auto until = std::chrono::steady_clock::now() + 5s;
  while (not std::filesystem::exists(path_)
         and std::chrono::steady_clock::now() < until) {
    std::this_thread::sleep_for(1ms);
  }
  EXPECT_TRUE(std::filesystem::exists(path_));
  const size_t after = count;
  log(200);
  sink->flush();
  sink.reset();
  reader.join();  // The old file is closed

  const auto old_lines = readLines(reader.copy());
  const auto new_lines = readLines(path_);
  EXPECT_GE(old_lines.size(), before);
  size_t from_new_after = 0;
  for (const auto &line : new_lines) {
    from_new_after += line.seq >= after ? 1 : 0;
  }
  EXPECT_EQ(from_new_after, count - after);
  std::vector<Line> lines = old_lines;
  lines.insert(lines.end(), new_lines.begin(), new_lines.end());
  EXPECT_EQ(lines.size(), count);
  expectOrderOfThreads(lines, 1, count);

  std::error_code ec;
  std::filesystem::remove(old_path, ec);
}
#endif

namespace {
  /// Lets threads meet: each waits until all have come
  class Barrier {
   public:
    explicit Barrier(size_t threads) : threads_(threads) {}

    void wait() {
      std::unique_lock lock(mutex_);
      const auto round = round_;
      if (++waiting_ == threads_) {
        waiting_ = 0;
        ++round_;
        condvar_.notify_all();
        return;
      }
      condvar_.wait(lock, [&] { return round_ != round; });
    }

   private:
    std::mutex mutex_;
    std::condition_variable condvar_;
    const size_t threads_;
    size_t waiting_ = 0;
    size_t round_ = 0;
  };

  /// Looks for the line of the event in the file, from the offset on;
  /// whole lines only. Moves the offset past the line if it is found.
  bool findLine(const std::filesystem::path &path,
                std::streamoff &offset,
                size_t thread,
                size_t seq) {
    std::ifstream in(path, std::ios::binary);
    in.seekg(offset);
    std::string text;
    while (std::getline(in, text) and not in.eof()) {
      const auto pos = text.rfind("  ");
      size_t t = 0;
      size_t n = 0;
      if (pos == std::string::npos
          or std::sscanf(text.c_str() + pos + 2, "t%zu n%zu", &t, &n) != 2
          or t != thread) {
        continue;
      }
      if (n == seq) {
        offset = static_cast<std::streamoff>(in.tellg());
        return true;
      }
      if (n > seq) {
        return false;
      }
    }
    return false;
  }
}  // namespace

/**
 * @test FlushFromManyThreads
 * @brief Tests that flush() returns with the events of the caller written
 * while other threads flush too, and the queue overflows.
 *
 * @given File sinks with small queues and buffers, and several threads.
 * @when Every thread logs a batch of events, then all of them flush at once,
 *       round after round.
 * @then After each flush() the last event of the caller is in the file; in
 *       the end every event is there once, in order.
 */
TEST_F(SinkToFileTest, FlushFromManyThreads) {
  constexpr size_t kThreads = 4;
  constexpr size_t kRounds = 100;
  struct Setup {
    size_t capacity;
    size_t buffer;
    size_t latency;
  };
  // A queue overflowing; a worker sleeping all the time; halves of a line
  for (const auto &setup :
       {Setup{16, 4096, 1}, Setup{16, 4096, 1000}, Setup{64, 256, 2}}) {
    SCOPED_TRACE("latency " + std::to_string(setup.latency));
    std::filesystem::remove(path_);
    sink_ = std::make_shared<SinkToFile>("file",
                                         Level::TRACE,
                                         path_,
                                         Sink::ThreadInfoType::NONE,
                                         setup.capacity,
                                         64,
                                         setup.buffer,
                                         setup.latency);
    // Pushes in flight are not waited for by flush(): the threads flush only
    // when all of them are done pushing
    Barrier barrier(kThreads);
    std::atomic_size_t missed = 0;
    std::vector<std::thread> threads;
    size_t per_thread = 0;
    for (size_t round = 0; round < kRounds; ++round) {
      per_thread += 1 + round * 7 % 40;
    }
    for (size_t t = 0; t < kThreads; ++t) {
      threads.emplace_back([&, t] {
        std::streamoff offset = 0;
        size_t seq = 0;
        for (size_t round = 0; round < kRounds; ++round) {
          for (size_t i = 1 + round * 7 % 40; i > 0; --i) {
            sink_->push("logger", Level::DEBUG, "t{} n{}", t, seq++);
          }
          barrier.wait();
          sink_->flush();
          if (not findLine(path_, offset, t, seq - 1)) {
            missed.fetch_add(1);
            // Wait for it, to go on from there
            for (int i = 0;
                 i < 1000 and not findLine(path_, offset, t, seq - 1);
                 ++i) {
              std::this_thread::sleep_for(1ms);
            }
          }
          barrier.wait();
        }
      });
    }
    for (auto &thread : threads) {
      thread.join();
    }
    sink_.reset();
    EXPECT_EQ(missed.load(), 0u) << "events not written on return of flush()";
    expectOrderOfThreads(readLines(path_), kThreads, per_thread);
  }
}

/**
 * @test StopUnderLoad
 * @brief Tests that a sink destroyed right after busy logging writes all.
 *
 * @given File sinks of various latencies with a small queue and buffer.
 * @when Several threads log at once, one of them flushing now and then, and
 *       the sink is destroyed as soon as they are done.
 * @then Every event is in the file once, those of every thread in order.
 */
TEST_F(SinkToFileTest, StopUnderLoad) {
  constexpr size_t kThreads = 3;
  constexpr size_t kEvents = 300;
  constexpr std::array<size_t, 5> kLatencies{1, 2, 5, 20, 1000};
  for (size_t iteration = 0; iteration < 30; ++iteration) {
    const size_t latency = kLatencies[iteration % kLatencies.size()];
    SCOPED_TRACE("iteration " + std::to_string(iteration));
    std::filesystem::remove(path_);
    sink_ = std::make_shared<SinkToFile>("file",
                                         Level::TRACE,
                                         path_,
                                         Sink::ThreadInfoType::NONE,
                                         32,
                                         64,
                                         4096,
                                         latency);
    std::vector<std::thread> threads;
    for (size_t t = 0; t < kThreads; ++t) {
      threads.emplace_back([&, t] {
        for (size_t seq = 0; seq < kEvents; ++seq) {
          sink_->push("logger", Level::DEBUG, "t{} n{}", t, seq);
          if (t == 0 and seq % 97 == 0) {
            sink_->flush();
          }
        }
      });
    }
    for (auto &thread : threads) {
      thread.join();
    }
    sink_.reset();
    const auto lines = readLines(path_);
    ASSERT_EQ(lines.size(), kThreads * kEvents);
    expectOrderOfThreads(lines, kThreads, kEvents);
  }
}

#ifndef _WIN32
/**
 * @test RotateUnderLoad
 * @brief Tests rotation while threads log and flush.
 *
 * @given A file sink with a small queue and buffer, and threads logging and
 *       flushing now and then.
 * @when The file is renamed and the sink rotated again and again, each time
 *       after the new file has appeared.
 * @then The files taken in the order of rotation hold every event once,
 *       those of every thread in order.
 */
TEST_F(SinkToFileTest, RotateUnderLoad) {
  constexpr size_t kThreads = 3;
  constexpr size_t kRotations = 20;
  sink_ = std::make_shared<SinkToFile>(
      "file", Level::TRACE, path_, Sink::ThreadInfoType::NONE, 32, 64, 4096, 1);
  std::atomic_bool stop = false;
  std::vector<size_t> counts(kThreads, 0);
  std::vector<std::thread> threads;
  for (size_t t = 0; t < kThreads; ++t) {
    threads.emplace_back([&, t] {
      size_t seq = 0;
      while (not stop.load()) {
        sink_->push("logger", Level::DEBUG, "t{} n{}", t, seq++);
        if (seq % 500 == 0) {
          sink_->flush();
        }
      }
      counts[t] = seq;
    });
  }
  std::vector<std::filesystem::path> files;
  bool reopened = true;
  while (reopened and files.size() < kRotations) {
    std::this_thread::sleep_for(1ms);
    files.emplace_back(path_.string() + "." + std::to_string(files.size()));
    std::filesystem::rename(path_, files.back());
    sink_->rotate();
    const auto until = std::chrono::steady_clock::now() + 5s;
    while (not std::filesystem::exists(path_)
           and std::chrono::steady_clock::now() < until) {
      std::this_thread::sleep_for(100us);
    }
    reopened = std::filesystem::exists(path_);
  }
  EXPECT_TRUE(reopened);
  stop.store(true);
  for (auto &thread : threads) {
    thread.join();
  }
  sink_->flush();
  sink_.reset();

  std::vector<size_t> next(kThreads, 0);
  files.push_back(path_);
  for (const auto &file : files) {
    for (const auto &line : readLines(file)) {
      ASSERT_LT(line.thread, kThreads);
      ASSERT_EQ(line.seq, next[line.thread]) << "thread " << line.thread;
      next[line.thread] = line.seq + 1;
    }
  }
  EXPECT_EQ(next, counts);
  files.pop_back();
  std::error_code ec;
  for (const auto &file : files) {
    std::filesystem::remove(file, ec);
  }
}

/**
 * @test RotateOpenFailure
 * @brief Tests rotation when the new file can't be open.
 *
 * @given A file sink logging steadily, its file renamed and a directory in
 *       its place.
 * @when The sink is rotated; later the directory is removed and the sink is
 *       rotated again.
 * @then The old file stays in use until the new one is open; the two hold
 *       every event once, in order.
 */
TEST_F(SinkToFileTest, RotateOpenFailure) {
  const std::filesystem::path old_path = path_.string() + ".old";
  sink_ = std::make_shared<SinkToFile>(
      "file", Level::TRACE, path_, Sink::ThreadInfoType::NONE, 64, 64, 4096, 2);
  std::atomic_bool stop = false;
  size_t count = 0;
  std::thread producer([&] {
    while (not stop.load()) {
      sink_->push("logger", Level::DEBUG, "t{} n{}", 0, count++);
      if (count % 64 == 0) {
        std::this_thread::sleep_for(50us);
      }
    }
  });
  std::this_thread::sleep_for(20ms);
  std::filesystem::rename(path_, old_path);
  std::filesystem::create_directory(path_);
  sink_->rotate();  // Can't open: the old file is written on
  std::this_thread::sleep_for(20ms);
  std::filesystem::remove(path_);
  sink_->rotate();
  const auto until = std::chrono::steady_clock::now() + 5s;
  while (not std::filesystem::is_regular_file(path_)
         and std::chrono::steady_clock::now() < until) {
    std::this_thread::sleep_for(100us);
  }
  EXPECT_TRUE(std::filesystem::is_regular_file(path_)) << "not reopened";
  std::this_thread::sleep_for(20ms);
  stop.store(true);
  producer.join();
  sink_.reset();

  auto lines = readLines(old_path);
  const auto rest = readLines(path_);
  lines.insert(lines.end(), rest.begin(), rest.end());
  expectOrderOfThreads(lines, 1, count);
  std::error_code ec;
  std::filesystem::remove(old_path, ec);
}

namespace {
  /// Limits the size of files the process writes: a write past the limit
  /// fails with EFBIG instead of raising SIGXFSZ
  class FileSizeLimit {
   public:
    explicit FileSizeLimit(rlim_t limit)
        : handler_(std::signal(SIGXFSZ, SIG_IGN)) {
      getrlimit(RLIMIT_FSIZE, &saved_);
      auto limited = saved_;
      limited.rlim_cur = limit;
      setrlimit(RLIMIT_FSIZE, &limited);
    }

    FileSizeLimit(const FileSizeLimit &) = delete;
    FileSizeLimit &operator=(const FileSizeLimit &) = delete;

    ~FileSizeLimit() {
      lift();
      std::signal(SIGXFSZ, handler_);
    }

    void lift() {
      setrlimit(RLIMIT_FSIZE, &saved_);
    }

   private:
    void (*handler_)(int);
    rlimit saved_{};
  };

  /// Exit code of the sink failing to write with AtFaultReactionType::TERMINATE
#ifdef EX_IOERR
  constexpr int kIoErrorExitCode = EX_IOERR;
#else
  constexpr int kIoErrorExitCode = 74;
#endif
}  // namespace

/**
 * @test WaitOnWriteError
 * @brief Tests AtFaultReactionType::WAIT: writing is retried until it works.
 *
 * @given A file sink whose writes fail, with events logged beyond what is
 *       written.
 * @when The sink is destroyed; later the writes work again.
 * @then Destruction waits for the writes; every event is written once, in
 *       order.
 */
TEST_F(SinkToFileTest, WaitOnWriteError) {
  constexpr size_t kEvents = 2000;  // Much more than the limit below
  FileSizeLimit limit(20000);
  sink_ = std::make_shared<SinkToFile>("file",
                                       Level::TRACE,
                                       path_,
                                       Sink::ThreadInfoType::NONE,
                                       256,
                                       64,
                                       16384,
                                       5,
                                       Sink::AtFaultReactionType::WAIT);
  std::atomic_bool stopped = false;
  std::thread stopper([&] {
    // Logging stops too once both halves of the buffer are full
    for (size_t seq = 0; seq < kEvents; ++seq) {
      sink_->push("logger", Level::DEBUG, "t{} n{}", 0, seq);
    }
    sink_.reset();
    stopped.store(true);
  });
  // The first retry is a second after the failure
  std::this_thread::sleep_for(300ms);
  EXPECT_FALSE(stopped.load()) << "stopped while the writes fail";
  limit.lift();
  stopper.join();

  const auto lines = readLines(path_);
  ASSERT_EQ(lines.size(), kEvents);
  expectOrderOfThreads(lines, 1, kEvents);
}

/**
 * @test IgnoreOnWriteError
 * @brief Tests AtFaultReactionType::IGNORE: what can't be written is
 * dropped.
 *
 * @given A file sink whose writes fail.
 * @when Events are logged, flushed, and the sink is destroyed.
 * @then Neither flush() nor destruction waits for the writes to work.
 */
TEST_F(SinkToFileTest, IgnoreOnWriteError) {
  FileSizeLimit limit(20000);
  sink_ = std::make_shared<SinkToFile>("file",
                                       Level::TRACE,
                                       path_,
                                       Sink::ThreadInfoType::NONE,
                                       256,
                                       64,
                                       16384,
                                       5,
                                       Sink::AtFaultReactionType::IGNORE);
  for (size_t seq = 0; seq < 2000; ++seq) {
    sink_->push("logger", Level::DEBUG, "t{} n{}", 0, seq);
  }
  const auto start = std::chrono::steady_clock::now();
  sink_->flush();
  sink_.reset();
  EXPECT_LT(std::chrono::steady_clock::now() - start, 1s);
}

#if GTEST_HAS_DEATH_TEST
namespace {
  /// Sink owned by a static object, as by a global logging system
  std::shared_ptr<SinkToFile> static_sink;  // NOLINT
}  // namespace

/**
 * @test TerminateOnWriteError
 * @brief Tests AtFaultReactionType::TERMINATE with the sink owned by a
 * static object.
 *
 * @given A file sink owned by a static object, with and without the
 *       background threads, whose writes fail.
 * @when Events are logged and flushed.
 * @then The process exits with the I/O error code at once.
 */
TEST_F(SinkToFileTest, TerminateOnWriteError) {
#ifdef GTEST_FLAG_SET
  GTEST_FLAG_SET(death_test_style, "threadsafe");
#else
  ::testing::GTEST_FLAG(death_test_style) = "threadsafe";
#endif
  for (const size_t latency : {size_t{5}, size_t{0}}) {
    SCOPED_TRACE("latency " + std::to_string(latency));
    EXPECT_EXIT(
        {
          alarm(10);  // Ends a hang with SIGALRM, failing the test
          const FileSizeLimit limit(20000);
          static_sink = std::make_shared<SinkToFile>(
              "file",
              Level::TRACE,
              path_,
              Sink::ThreadInfoType::NONE,
              256,
              64,
              16384,
              latency,
              Sink::AtFaultReactionType::TERMINATE);
          for (size_t seq = 0; seq < 2000; ++seq) {
            static_sink->push("logger", Level::DEBUG, "t{} n{}", 0, seq);
          }
          static_sink->flush();
          std::_Exit(0);  // Not reached: the write fails before
        },
        ::testing::ExitedWithCode(kIoErrorExitCode),
        "");
  }
}
#endif
#endif

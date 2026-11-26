/**
 * Copyright Soramitsu Co., 2021-2023
 * Copyright Quadrivium Co., 2023
 * All Rights Reserved
 * SPDX-License-Identifier: Apache-2.0
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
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
#include <sys/resource.h>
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
  size_t countLines(const std::filesystem::path &path) {
    std::ifstream in(path);
    return std::count(std::istreambuf_iterator<char>(in),
                      std::istreambuf_iterator<char>(),
                      '\n');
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

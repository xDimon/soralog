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
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include <streambuf>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "soralog/impl/sink_to_console.hpp"
#include "soralog/source_location.hpp"
#include "soralog/util.hpp"

#if __cplusplus >= 202002L
#include <latch>
#endif

using namespace soralog;
using namespace testing;
using namespace std::chrono_literals;

/**
 * @class SinkToConsoleTest
 * @brief Test fixture for testing logging to console using SinkToConsole.
 *
 * This fixture provides a helper FakeLogger class to interact with the sink.
 */
class SinkToConsoleTest : public ::testing::Test {
 public:
  /**
   * @class FakeLogger
   * @brief A simple logger wrapper around SinkToConsole for testing.
   *
   * This mock logger directly writes debug messages to the SinkToConsole instance.
   */
  struct FakeLogger {
    explicit FakeLogger(std::shared_ptr<SinkToConsole> sink)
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
     * @brief Flushes the sink, ensuring all messages are written to the console.
     */
    void flush() {
      sink_->flush();
    }

   private:
    std::shared_ptr<SinkToConsole> sink_;
  };

  /**
   * @brief Creates a FakeLogger instance with a SinkToConsole backend.
   * @param latency The latency for the sink (controls delayed writes).
   * @return A shared pointer to a FakeLogger instance.
   */
  std::shared_ptr<FakeLogger> createLogger(std::chrono::milliseconds latency) {
    auto sink = std::make_shared<SinkToConsole>(
        "console",
        Level::TRACE,
        SinkToConsole::Stream::STDOUT,  // Standard output stream
        false,                          // No color formatting
        Sink::ThreadInfoType::ID,       // Log thread ID
        4,                              // Capacity: 4 events
        64,                             // Max message length: 64 bytes
        16384,                          // Buffer size: 16 KB
        latency.count());
    return std::make_shared<FakeLogger>(std::move(sink));
  }
};

/**
 * @test Logging
 * @brief Tests logging behavior with a console sink.
 *
 * @given A logger writing to a console sink with a specified latency.
 * @when Multiple messages are logged with varying delays.
 * @then The messages appear in the console output.
 */
TEST_F(SinkToConsoleTest, Logging) {
  auto logger = createLogger(20ms);
  auto delay = 1ms;
  int count = 100;

  // Logging in multiple rounds with varying delays
  for (int round = 1; round <= 3; ++round) {
    for (int i = 1; i <= count; ++i) {
      logger->debug(
          "round: {}, message: {}, delay: {}ms", round, i, abs(i - count / 2));
      std::this_thread::sleep_for(delay * abs(i - count / 2));
    }
  }

  // Ensure all buffered logs are flushed
  logger->flush();
}

/**
 * @test NonZeroLatencyLogging
 * @brief Tests delayed logging behavior with a non-zero latency.
 *
 * @given A sink with a one-second latency.
 * @when Messages are logged every half-second.
 * @then Messages are written to the console in pairs due to buffering.
 * @note This test is disabled as it requires manual observation.
 */
TEST_F(SinkToConsoleTest, DISABLED_NonZeroLatencyLogging) {
  auto logger = createLogger(1000ms);
  auto delay = 500ms;

  logger->debug("Uno");
  std::this_thread::sleep_for(delay);
  logger->debug("Dos");
  std::this_thread::sleep_for(delay);
  logger->debug("Tres");
  std::this_thread::sleep_for(delay);
  logger->debug("Cuatro");
  std::this_thread::sleep_for(delay);
  logger->flush();
}

/**
 * @test ZeroLatencyLogging
 * @brief Tests immediate logging behavior with zero latency.
 *
 * @given A sink with zero-latency.
 * @when Messages are logged every half-second.
 * @then Messages are written to the console immediately.
 * @note The output is checked by manual observation only.
 */
TEST_F(SinkToConsoleTest, ZeroLatencyLogging) {
  auto logger = createLogger(0ms);
  auto delay = 500ms;

  logger->debug("Uno");
  std::this_thread::sleep_for(delay);
  logger->debug("Dos");
  std::this_thread::sleep_for(delay);
  logger->debug("Tres");
  std::this_thread::sleep_for(delay);
  logger->debug("Cuatro");
  std::this_thread::sleep_for(delay);
  logger->flush();
}

/**
 * @test MultithreadLogging
 * @brief Tests concurrent logging behavior in a multi-threaded environment.
 *
 * @given A sink with 40ms latency and multiple threads.
 * @when Multiple threads log messages simultaneously.
 * @then The messages are written to the console without corruption.
 */
TEST_F(SinkToConsoleTest, MultithreadLogging) {
  auto logger = createLogger(40ms);

  size_t threads_n = 10;
  size_t iters_n = 100;

#if __cplusplus >= 202002L
  std::latch latch(threads_n);  // Synchronization barrier for thread start
#endif

  std::mutex m;  // Keeps the last messages of an iteration together
  auto task = [&] {
#if __cplusplus >= 202002L
    latch.arrive_and_wait();  // Ensure all threads start simultaneously
#endif
    for (size_t i = 0; i < iters_n; ++i) {
      logger->debug("iteration {}.1", i);
      logger->debug("iteration {}.2", i);
      logger->debug("iteration {}.3", i);
      logger->debug("iteration {}.4", i);
      logger->debug("iteration {}.5", i);
      logger->debug("iteration {}.6", i);
      logger->debug("iteration {}.7", i);
      std::unique_lock l(m);
      logger->debug("iteration {}.8", i);
      logger->debug("iteration {}.9", i);
      logger->debug("iteration {}.0", i);
    }
  };

  std::vector<std::thread> threads;
  for (size_t i = 0; i < threads_n; ++i) {
    threads.emplace_back([&] {
      // Start logging task in each thread
      task();
    });
  }

  // Wait for all threads to complete
  for (auto &t : threads) {
    t.join();
  }
}
namespace {

  /// Stream buffer remembering which tagged lines ("W<n>") have been written
  /// to it and which of them have been pushed out by a flush of the stream.
  class FlushTrackingBuffer : public std::streambuf {
   public:
    /// Where a tagged line is.
    enum class State : uint8_t { kNotWritten, kWritten, kFlushed };

    /// Tells where the line is, and forgets it if it is flushed.
    State take(const std::string &tag) {
      std::scoped_lock lock(mutex_);
      if (written_.count(tag) != 0) {
        return State::kWritten;
      }
      return flushed_.erase(tag) != 0 ? State::kFlushed : State::kNotWritten;
    }

   protected:
    std::streamsize xsputn(const char *data, std::streamsize size) override {
      std::scoped_lock lock(mutex_);
      const std::string_view chunk(data, static_cast<size_t>(size));
      for (auto from = chunk.find("W<"); from != std::string_view::npos;
           from = chunk.find("W<", from)) {
        const auto to = chunk.find('>', from);
        written_.emplace(chunk.substr(from, to - from + 1));
        from = to;
      }
      return size;
    }

    int_type overflow(int_type ch) override {
      return ch;
    }

    int sync() override {
      std::scoped_lock lock(mutex_);
      flushed_.merge(written_);
      return 0;
    }

   private:
    std::mutex mutex_;
    std::set<std::string> written_;
    std::set<std::string> flushed_;
  };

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
 * @test FlushPushesStreamOut
 * @brief Tests that flush() pushes the line of its caller out of the stream.
 *
 * @given A console sink writing into a buffered stream; a thread stuck while
 *        its event is being built, so the worker holds fresh events back;
 *        another thread logging meanwhile.
 * @when A thread logs a line and calls flush(), again and again.
 * @then Every time flush() returns, the line is written and the stream is
 *       flushed after it.
 * @note The worker taking the request of flush() is a matter of chance:
 *       a thread sanitizer slows the threads down and makes it frequent.
 */
TEST_F(SinkToConsoleTest, FlushPushesStreamOut) {
#if not SORALOG_RING_PER_THREAD
  GTEST_SKIP() << "Events are held back for the order with a ring per thread";
#endif
  FlushTrackingBuffer buffer;
  auto *const stdout_buffer = std::cout.rdbuf(&buffer);
  size_t rounds = 0;
  size_t not_flushed = 0;
  size_t not_written = 0;
  {
    auto sink = std::make_shared<SinkToConsole>("console",
                                                Level::TRACE,
                                                SinkToConsole::Stream::STDOUT,
                                                false,
                                                Sink::ThreadInfoType::NONE,
                                                1024,   // Capacity of a ring
                                                64,     // Max message length
                                                16384,  // Buffer size: 16 KB
                                                1000);  // Latency: 1 s
    Sink &base = *sink;
    // The deadline is ahead after the first flush: the worker holds back
    sink->push("logger", Level::DEBUG, "first");
    sink->flush();

    std::atomic_bool entered = false;
    std::atomic_bool open = false;
    std::thread stuck([&] {
      sink->push("logger", Level::DEBUG, "{}", Gate{&entered, &open});
    });
    while (not entered.load()) {
      std::this_thread::sleep_for(1ms);
    }

    // Keeps the worker waking up to write events held back
    std::atomic_bool stop = false;
    std::thread other([&] {
      for (size_t n = 0; not stop.load(); ++n) {
        sink->push("logger", Level::DEBUG, "other {}", n);
        if (n % 64 == 0) {
          base.async_flush();
        }
        const auto until = std::chrono::steady_clock::now() + 3us;
        while (std::chrono::steady_clock::now() < until) {
        }
      }
    });

    const auto end = std::chrono::steady_clock::now() + 1s;
    for (; std::chrono::steady_clock::now() < end; ++rounds) {
      const auto tag = "W<" + std::to_string(rounds) + ">";
      sink->push("logger", Level::DEBUG, "{}", tag);
      sink->flush();
      switch (buffer.take(tag)) {
        case FlushTrackingBuffer::State::kNotWritten:
          ++not_written;
          break;
        case FlushTrackingBuffer::State::kWritten:
          ++not_flushed;
          break;
        case FlushTrackingBuffer::State::kFlushed:
          break;
      }
    }

    stop.store(true);
    other.join();
    open.store(true);
    stuck.join();
  }
  // Checked with the output restored: failures are printed there
  std::cout.rdbuf(stdout_buffer);
  EXPECT_GT(rounds, 0u);
  EXPECT_EQ(not_written, 0u) << "of " << rounds;
  EXPECT_EQ(not_flushed, 0u) << "of " << rounds;
}

/**
 * @test UseColor
 * @brief Tests the decision of automatic color.
 *
 * @given Each combination of a terminal or not and of NO_COLOR.
 * @when useColor() decides.
 * @then Colors go to a terminal only, and only while NO_COLOR is not set or
 *       empty.
 */
TEST(SinkToConsoleColorTest, UseColor) {
  EXPECT_TRUE(SinkToConsole::useColor(true, nullptr));
  EXPECT_TRUE(SinkToConsole::useColor(true, ""));
  EXPECT_FALSE(SinkToConsole::useColor(true, "1"));
  EXPECT_FALSE(SinkToConsole::useColor(false, nullptr));
  EXPECT_FALSE(SinkToConsole::useColor(false, "1"));
}

namespace {
  /// Lines a console sink writes to stdout with the given color setting
  std::string consoleOutput(std::optional<bool> color) {
    std::stringstream out;
    auto *const stdout_buffer = std::cout.rdbuf(out.rdbuf());
    {
      SinkToConsole sink("console",
                         Level::TRACE,
                         SinkToConsole::Stream::STDOUT,
                         color,
                         Sink::ThreadInfoType::NONE,
                         16,
                         128,
                         16384,
                         0);
      sink.push("logger", Level::INFO, "message");
      sink.flush();
    }
    std::cout.rdbuf(stdout_buffer);
    return out.str();
  }
}  // namespace

/**
 * @test AutoColor
 * @brief Tests the settings of color of a console sink.
 *
 * @given NO_COLOR set, then NO_COLOR as it was.
 * @when A line is written with color always, never and automatic.
 * @then "Always" writes escape codes whatever NO_COLOR is; "never" writes
 *       none; "automatic" writes none with NO_COLOR set.
 */
TEST(SinkToConsoleColorTest, AutoColor) {
  const auto *saved = std::getenv("NO_COLOR");  // NOLINT(concurrency-mt-unsafe)
  std::optional<std::string> previous;
  if (saved != nullptr) {
    previous = saved;
  }
#ifdef _WIN32
  _putenv_s("NO_COLOR", "1");
#else
  setenv("NO_COLOR", "1", 1);  // NOLINT(concurrency-mt-unsafe)
#endif

  EXPECT_NE(consoleOutput(true).find('\x1b'), std::string::npos);
  EXPECT_EQ(consoleOutput(false).find('\x1b'), std::string::npos);
  auto automatic = consoleOutput(std::nullopt);
  EXPECT_EQ(automatic.find('\x1b'), std::string::npos) << automatic;
  EXPECT_NE(automatic.find("logger  message"), std::string::npos) << automatic;

#ifdef _WIN32
  _putenv_s("NO_COLOR", previous ? previous->c_str() : "");
#else
  if (previous) {
    setenv("NO_COLOR", previous->c_str(), 1);  // NOLINT(concurrency-mt-unsafe)
  } else {
    unsetenv("NO_COLOR");  // NOLINT(concurrency-mt-unsafe)
  }
#endif
}

/**
 * @test LongestLineFitsBuffer
 * @brief Tests that the longest line fits into the buffer of the sink.
 *
 * @given A sink with the smallest buffer it allows, a thread name of 15
 *        characters, a logger name of 31 and the place of the call, with and
 *        without colors.
 * @when Messages up to the length limit are logged and flushed.
 * @then Every line is written whole; under AddressSanitizer nothing is
 *       written past the buffer.
 */
TEST(SinkToConsoleBufferTest, LongestLineFitsBuffer) {
  std::array<char, 16> saved_name{};
  util::getThreadName(saved_name);
  util::setThreadName("123456789012345");
  static const SourceLocation place{"abcdefghijabcdefghijabcdefghij.c",
                                    4000000000u};
  const std::string logger(31, 'n');
  constexpr size_t kLimit = 64;
  for (const bool color : {false, true}) {
    std::stringstream out;
    auto *const stdout_buffer = std::cout.rdbuf(out.rdbuf());
    size_t lines = 0;
    {
      SinkToConsole sink("console",
                         Level::TRACE,
                         SinkToConsole::Stream::STDOUT,
                         color,
                         Sink::ThreadInfoType::NAME,
                         16,
                         kLimit,
                         2 * kLimit,  // The smallest buffer the sink allows
                         1000,
                         {},
                         true);
      for (size_t size = 0; size <= kLimit; ++size) {
        sink.push(&place, logger, Level::INFO, "{}", std::string(size, 'm'));
        ++lines;
      }
      sink.flush();
    }
    std::cout.rdbuf(stdout_buffer);
    const auto text = out.str();
    EXPECT_EQ(static_cast<size_t>(std::count(text.begin(), text.end(), '\n')),
              lines)
        << "color " << color;
    EXPECT_NE(text.find(std::string(kLimit, 'm')), std::string::npos)
        << "color " << color;
  }
  util::setThreadName(saved_name.data());
}

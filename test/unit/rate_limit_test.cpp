/**
 * Copyright Quadrivium LLC
 * All Rights Reserved
 * SPDX-License-Identifier: Apache-2.0
 */

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

#include <fmt/format.h>

#include <soralog/macro.hpp>

using namespace soralog;
using namespace std::chrono_literals;

namespace {

  /// Logger for macros: counts the lines and remembers the last one; its
  /// level can be changed
  struct CountingLogger {
    template <typename Format, typename... Args>
    void log(Level, const Format &format, const Args &...args) {
      last = fmt::vformat(detail::compile_string_to_view(format),
                          fmt::make_format_args(args...));
      lines.fetch_add(1);
    }

    Level level() const {
      return current;
    }

    Level current = Level::TRACE;
    std::atomic<size_t> lines = 0;
    std::string last;
  };

}  // namespace

/**
 * @test RateLimitState
 * @brief Tests the state of a call site that logs once per interval.
 *
 * @given A fresh state and an interval of 100 ns of a made-up clock.
 * @when Calls come at chosen moments.
 * @then The first one logs; those within the interval after it are
 *       suppressed and counted; the first one after the interval logs and
 *       gets the count, which starts again from zero.
 */
TEST(RateLimitTest, RateLimitState) {
  detail::RateLimit state;
  EXPECT_EQ(state.take(1000, 100), 0u);
  EXPECT_FALSE(state.take(1001, 100).has_value());
  EXPECT_FALSE(state.take(1099, 100).has_value());
  EXPECT_EQ(state.take(1100, 100), 2u);
  EXPECT_FALSE(state.take(1150, 100).has_value());
  EXPECT_EQ(state.take(5000, 100), 1u);
  EXPECT_EQ(state.take(5100, 100), 0u);
}

/**
 * @test Limit
 * @brief Tests SL_INFO_LIMIT within one interval and after it.
 *
 * @given A logger.
 * @when A call site with an interval of an hour is called 100 times; then a
 *       call site with an interval of zero, 3 times.
 * @then The first site logs once, its first call; the second logs every
 *       call, without a count.
 */
TEST(RateLimitTest, Limit) {
  auto logger = std::make_shared<CountingLogger>();
  for (int i = 0; i < 100; ++i) {
    SL_INFO_LIMIT(logger, 1h, "call {}", i);
  }
  EXPECT_EQ(logger->lines.load(), 1u);
  EXPECT_EQ(logger->last, "call 0");

  for (int i = 0; i < 3; ++i) {
    SL_WARN_LIMIT(logger, 0s, "every {}", i);
  }
  EXPECT_EQ(logger->lines.load(), 4u);
  EXPECT_EQ(logger->last, "every 2");
}

/**
 * @test LimitCountsSuppressed
 * @brief Tests the count of suppressed calls in the next line.
 *
 * @given A logger and a call site with an interval of 500 ms: long enough
 *        for the first 50 calls on a loaded machine.
 * @when The site is called 50 times at once, then once after the interval.
 * @then The last line says that 49 calls were suppressed.
 */
TEST(RateLimitTest, LimitCountsSuppressed) {
  auto logger = std::make_shared<CountingLogger>();
  auto call = [&](int i) { SL_ERROR_LIMIT(logger, 500ms, "error {}", i); };
  for (int i = 0; i < 50; ++i) {
    call(i);
  }
  std::this_thread::sleep_for(600ms);
  call(50);
  EXPECT_EQ(logger->lines.load(), 2u);
  EXPECT_EQ(logger->last, "error 50 (+49 suppressed)");
}

/**
 * @test LimitIsSharedByThreads
 * @brief Tests that the state of a call site is one for all the threads.
 *
 * @given A logger and 8 threads.
 * @when Each thread calls the same SL_INFO_LIMIT site with an interval of an
 *       hour 1000 times, and the same SL_INFO_ONCE site 1000 times.
 * @then Each site logs once in all.
 */
TEST(RateLimitTest, LimitIsSharedByThreads) {
  auto logger = std::make_shared<CountingLogger>();
  std::vector<std::thread> threads;
  for (int t = 0; t < 8; ++t) {
    threads.emplace_back([&] {
      for (int i = 0; i < 1000; ++i) {
        SL_INFO_LIMIT(logger, 1h, "limited");
        SL_INFO_ONCE(logger, "once");
      }
    });
  }
  for (auto &thread : threads) {
    thread.join();
  }
  EXPECT_EQ(logger->lines.load(), 2u);
}

/**
 * @test EveryN
 * @brief Tests SL_DEBUG_EVERY_N.
 *
 * @given A logger.
 * @when A call site logging every 3rd call is called 10 times.
 * @then Calls 1, 4, 7 and 10 log.
 */
TEST(RateLimitTest, EveryN) {
  auto logger = std::make_shared<CountingLogger>();
  std::vector<int> logged;
  for (int i = 1; i <= 10; ++i) {
    auto before = logger->lines.load();
    SL_DEBUG_EVERY_N(logger, 3, "call {}", i);
    if (logger->lines.load() != before) {
      logged.push_back(i);
    }
  }
  EXPECT_EQ(logged, (std::vector<int>{1, 4, 7, 10}));
}

/**
 * @test Once
 * @brief Tests SL_CRITICAL_ONCE and SL_LOG_ONCE.
 *
 * @given A logger.
 * @when Each of the call sites is called 5 times.
 * @then Each logs its first call only.
 */
TEST(RateLimitTest, Once) {
  auto logger = std::make_shared<CountingLogger>();
  for (int i = 0; i < 5; ++i) {
    SL_CRITICAL_ONCE(logger, "critical {}", i);
    SL_LOG_ONCE(logger, Level::VERBOSE, "verbose {}", i);
  }
  EXPECT_EQ(logger->lines.load(), 2u);
  EXPECT_EQ(logger->last, "verbose 0");
}

/**
 * @test ArgumentOfMacro
 * @brief Tests that a rate-limited macro can be an argument of another macro.
 *
 * @given A logger.
 * @when SL_INFO_LIMIT with arguments is the statement of EXPECT_NO_THROW.
 * @then The code compiles and the line is logged.
 */
TEST(RateLimitTest, ArgumentOfMacro) {
  auto logger = std::make_shared<CountingLogger>();
  EXPECT_NO_THROW(SL_INFO_LIMIT(logger, 1h, "In a macro: {} and {}", 1, 2));
  EXPECT_EQ(logger->last, "In a macro: 1 and 2");
}

/**
 * @test LevelFirst
 * @brief Tests that a call at a level the logger drops does not count.
 *
 * @given A logger at the WARN level.
 * @when A SL_INFO_ONCE site is called; then the level is raised to INFO and
 *       the same site is called again.
 * @then Nothing is logged at first; the first call at the raised level logs.
 */
TEST(RateLimitTest, LevelFirst) {
  auto logger = std::make_shared<CountingLogger>();
  logger->current = Level::WARN;
  auto call = [&](int i) { SL_INFO_ONCE(logger, "once {}", i); };
  call(1);
  EXPECT_EQ(logger->lines.load(), 0u);
  logger->current = Level::INFO;
  call(2);
  call(3);
  EXPECT_EQ(logger->lines.load(), 1u);
  EXPECT_EQ(logger->last, "once 2");
}

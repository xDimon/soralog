/**
 * Copyright Soramitsu Co., 2021-2023
 * Copyright Quadrivium Co., 2023
 * All Rights Reserved
 * SPDX-License-Identifier: Apache-2.0
 */

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <thread>
#include <vector>

#include <soralog/tick_clock.hpp>

#if defined(__SIZEOF_INT128__)
#include "clock_mapping.hpp"
#endif

using namespace soralog;
using namespace std::chrono_literals;

/**
 * @test TickClockTest.WithinWallClock
 * @given The clock of event timestamps.
 * @when Ticks are taken between two readings of system_clock and translated.
 * @then The time point lies between the readings, within a millisecond: an
 *       error up to that is closed gradually, over the next seconds.
 */
TEST(TickClockTest, WithinWallClock) {
  for (int i = 0; i < 100; ++i) {
    const auto before = std::chrono::system_clock::now();
    const auto ticks = TickClock::ticks();
    const auto after = std::chrono::system_clock::now();
    const auto time = TickClock::toTimePoint(ticks);
    EXPECT_GE(time, before - 1ms);
    EXPECT_LE(time, after + 1ms);
    std::this_thread::sleep_for(1ms);
  }
}

/**
 * @test TickClockTest.NeverBackWithinThread
 * @given Several threads taking and translating ticks for longer than the
 * interval between adjustments of the translation.
 * @when Each thread compares every time point with its previous one.
 * @then No time point is before the previous one of the same thread.
 */
TEST(TickClockTest, NeverBackWithinThread) {
  constexpr int kThreads = 4;
  std::atomic<int64_t> back{0};
  std::atomic<int64_t> total{0};
  std::vector<std::thread> threads;
  const auto until = std::chrono::steady_clock::now() + 1500ms;
  for (int i = 0; i < kThreads; ++i) {
    threads.emplace_back([&] {
      int64_t count = 0;
      int64_t steps_back = 0;
      auto previous = TickClock::toTimePoint(TickClock::ticks());
      while (std::chrono::steady_clock::now() < until) {
        for (int k = 0; k < 1000; ++k, ++count) {
          const auto time = TickClock::toTimePoint(TickClock::ticks());
          steps_back += time < previous ? 1 : 0;
          previous = time;
        }
        std::this_thread::sleep_for(100us);
      }
      back += steps_back;
      total += count;
    });
  }
  for (auto &thread : threads) {
    thread.join();
  }
  EXPECT_GT(total.load(), 0);
  EXPECT_EQ(back.load(), 0);
}

#if defined(__SIZEOF_INT128__)

namespace {

  using detail::ClockMapping;

  constexpr int64_t kSec = 1'000'000'000;
  constexpr int64_t kWall0 = 1'700'000'000LL * kSec;
  constexpr uint64_t kTicks0 = 123'456'789;

  /// Rate of a counter making the given ticks per second, fixed point
  uint64_t rateOf(double ticks_per_sec) {
    return static_cast<uint64_t>(
        std::ldexp(1e9 / ticks_per_sec, ClockMapping::kShift));
  }

  /**
   * @brief Drives a mapping as the library does: ticks are translated in
   * order, an adjustment is made with the wall clock when it is due.
   */
  class Driver {
   public:
    /**
     * @param ticks_per_sec Nominal rate of the counter.
     * @param wall Wall clock as a function of ticks, nanoseconds.
     */
    Driver(double ticks_per_sec, std::function<int64_t(uint64_t)> wall)
        : wall_(std::move(wall)) {
      mapping_.start(rateOf(ticks_per_sec), kTicks0, wall_(kTicks0));
    }

    /// Translates the ticks, adjusts the mapping at them if due
    int64_t translate(uint64_t ticks) {
      bool due = false;
      auto ns = mapping_.translate(ticks, due);
      if (due) {
        mapping_.adjust(ticks, wall_(ticks));
        ++adjustments_;
      }
      return ns;
    }

    /// Translates without adjusting
    int64_t peek(uint64_t ticks) const {
      bool due = false;
      return mapping_.translate(ticks, due);
    }

    int64_t wall(uint64_t ticks) const {
      return wall_(ticks);
    }

    int adjustments() const {
      return adjustments_;
    }

   private:
    std::function<int64_t(uint64_t)> wall_;
    ClockMapping mapping_;
    int adjustments_ = 0;
  };

  /// Wall clock running at the given rate against a counter of 1 GHz
  std::function<int64_t(uint64_t)> wallAtRate(double ppm, int64_t offset = 0) {
    return [=](uint64_t ticks) {
      const auto elapsed = static_cast<double>(ticks - kTicks0);
      return kWall0 + offset
           + static_cast<int64_t>(std::llround(elapsed * (1 + ppm * 1e-6)));
    };
  }

}  // namespace

/**
 * @test ClockMappingTest.NominalRate
 * @given A mapping started at the nominal rate of the counter.
 * @when Ticks are translated before any adjustment.
 * @then The result is the start time plus ticks at that rate, to within a
 * nanosecond, also for a rate of a fraction of a nanosecond per tick.
 */
TEST(ClockMappingTest, NominalRate) {
  for (const double ticks_per_sec : {1e9, 24e6, 3.2e9}) {
    ClockMapping mapping;
    mapping.start(rateOf(ticks_per_sec), kTicks0, kWall0);
    for (const int64_t ms : {0, 1, 250, 999, 1500, 3000}) {
      const auto ticks =
          kTicks0
          + static_cast<uint64_t>(std::llround(ticks_per_sec * ms / 1000));
      bool due = false;
      const auto ns = mapping.translate(ticks, due);
      EXPECT_NEAR(static_cast<double>(ns - kWall0), ms * 1e6, 1.0)
          << ticks_per_sec << " ticks/s at " << ms << " ms";
      EXPECT_EQ(due, ms >= 1000);
    }
  }
}

/**
 * @test ClockMappingTest.FollowsRate
 * @given A wall clock 50 ppm faster than the nominal rate of the counter.
 * @when Ticks are translated in order for a minute, with adjustments.
 * @then The error falls below a microsecond, the result never goes back.
 */
TEST(ClockMappingTest, FollowsRate) {
  Driver driver(1e9, wallAtRate(50));
  int64_t previous = 0;
  int64_t worst_late = 0;
  for (uint64_t ms = 0; ms <= 60'000; ++ms) {
    const auto ticks = kTicks0 + ms * 1'000'000;
    const auto ns = driver.translate(ticks);
    ASSERT_GE(ns, previous) << "at " << ms << " ms";
    previous = ns;
    if (ms >= 30'000) {
      worst_late = std::max(worst_late, std::abs(driver.wall(ticks) - ns));
    }
  }
  EXPECT_GE(driver.adjustments(), 59);
  EXPECT_LT(worst_late, 1'000);
}

/**
 * @test ClockMappingTest.ClosesErrorGradually
 * @given A mapping that follows the wall clock, when the wall clock moves
 * 400 us ahead: below the step limit.
 * @when The mapping is adjusted.
 * @then At the adjustment the result stays as it was, then it comes to the
 * wall clock within seconds, never going back.
 */
TEST(ClockMappingTest, ClosesErrorGradually) {
  constexpr int64_t kError = 400'000;
  int64_t offset = 0;
  Driver driver(1e9, [&](uint64_t ticks) {
    return kWall0 + offset + static_cast<int64_t>(ticks - kTicks0);
  });
  driver.translate(kTicks0 + kSec);
  offset = kError;
  const auto at = kTicks0 + 2 * kSec;
  const auto before = driver.peek(at);
  EXPECT_NEAR(static_cast<double>(driver.wall(at) - before), kError, 1.0);
  driver.translate(at);
  ASSERT_EQ(driver.adjustments(), 2);
  EXPECT_EQ(driver.peek(at), before);

  int64_t previous = before;
  for (uint64_t ms = 2001; ms <= 30'000; ++ms) {
    const auto ns = driver.translate(kTicks0 + ms * 1'000'000);
    ASSERT_GE(ns, previous) << "at " << ms << " ms";
    previous = ns;
  }
  const auto end = kTicks0 + 30 * kSec;
  EXPECT_LT(std::abs(driver.wall(end) - driver.peek(end)), 1'000);
}

/**
 * @test ClockMappingTest.FollowsSetWallClock
 * @given A wall clock set forward, then back, by much more than the step
 * limit.
 * @when The mapping is adjusted after each change.
 * @then The result follows the wall clock at once.
 */
TEST(ClockMappingTest, FollowsSetWallClock) {
  for (const int64_t shift : {5 * kSec, -5 * kSec}) {
    int64_t offset = 0;
    Driver driver(1e9, [&](uint64_t ticks) {
      return kWall0 + offset + static_cast<int64_t>(ticks - kTicks0);
    });
    driver.translate(kTicks0 + kSec);
    offset = shift;
    const auto at = kTicks0 + 2 * kSec;
    driver.translate(at);
    EXPECT_EQ(driver.adjustments(), 2);
    EXPECT_LT(std::abs(driver.wall(at) - driver.peek(at)), 2);
    const auto later = at + kSec / 2;
    EXPECT_LT(std::abs(driver.wall(later) - driver.peek(later)), 2);
  }
}

/**
 * @test ClockMappingTest.EarlierTicksAfterAdjustment
 * @given Ticks taken before an adjustment, translated before and after it,
 * while the wall clock changes its rate.
 * @when The translations are compared.
 * @then They are equal: the adjustment does not change the past of the
 * current piece of the translation.
 */
TEST(ClockMappingTest, EarlierTicksAfterAdjustment) {
  // The wall clock changes its rate between +200 and -200 ppm every period
  constexpr auto kPeriod = static_cast<uint64_t>(kSec + kSec / 100);
  Driver driver(1e9, [&](uint64_t ticks) {
    auto elapsed = ticks - kTicks0;
    double ns = 0;
    for (uint64_t period = 0; elapsed > 0; ++period) {
      const auto part = std::min(elapsed, kPeriod);
      ns += static_cast<double>(part) * (period % 2 == 0 ? 1.0002 : 0.9998);
      elapsed -= part;
    }
    return kWall0 + static_cast<int64_t>(std::llround(ns));
  });
  for (uint64_t period = 1; period <= 10; ++period) {
    const auto at = kTicks0 + period * kPeriod;
    std::vector<int64_t> before;
    for (uint64_t lag = 0; lag <= 1'000'000; lag += 100'000) {
      before.push_back(driver.peek(at - lag));
    }
    driver.translate(at);
    size_t i = 0;
    for (uint64_t lag = 0; lag <= 1'000'000; lag += 100'000, ++i) {
      EXPECT_EQ(driver.peek(at - lag), before[i])
          << "period " << period << " lag " << lag;
    }
  }
  EXPECT_EQ(driver.adjustments(), 10);
}

/**
 * @test ClockMappingTest.ReadersDuringAdjustments
 * @given Threads translating ticks while another thread adjusts the mapping
 * as often as it can.
 * @when Each reader checks the result against the adjustments made.
 * @then Every result is one of a consistent set of parameters: close to the
 * wall clock, which the adjustments keep at the nominal rate.
 */
TEST(ClockMappingTest, ReadersDuringAdjustments) {
  ClockMapping mapping;
  mapping.start(rateOf(1e9), kTicks0, kWall0);
  std::atomic<bool> stop{false};
  std::atomic<int64_t> wrong{0};
  std::vector<std::thread> readers;
  for (int i = 0; i < 3; ++i) {
    readers.emplace_back([&] {
      uint64_t ticks = kTicks0;
      while (not stop.load(std::memory_order_relaxed)) {
        ticks += 1'000;
        bool due = false;
        const auto ns = mapping.translate(ticks, due);
        const auto expected = kWall0 + static_cast<int64_t>(ticks - kTicks0);
        wrong += std::abs(ns - expected) > 10 ? 1 : 0;
      }
    });
  }
  for (uint64_t step = 1; step <= 200'000; ++step) {
    const auto ticks = kTicks0 + step * 10'000;
    mapping.adjust(ticks, kWall0 + static_cast<int64_t>(ticks - kTicks0));
  }
  stop = true;
  for (auto &reader : readers) {
    reader.join();
  }
  EXPECT_EQ(wrong.load(), 0);
}

#endif  // defined(__SIZEOF_INT128__)

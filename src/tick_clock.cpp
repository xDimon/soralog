/**
 * Copyright Soramitsu Co., 2021-2023
 * Copyright Quadrivium Co., 2023
 * All Rights Reserved
 * SPDX-License-Identifier: Apache-2.0
 */

#include <soralog/tick_clock.hpp>

#if SORALOG_CLOCK_COUNTER

#include <atomic>
#include <cstdint>
#include <limits>
#include <thread>

#if defined(__linux__)
#include <array>
#include <cstdio>
#include <cstring>
#include <ctime>
#endif

#include "clock_mapping.hpp"

namespace soralog {

  namespace {

    using detail::ClockMapping;

    /// Reads the counter after the preceding instructions are done
    uint64_t orderedTicks() noexcept {
#if defined(__APPLE__)
      return mach_continuous_time();
#elif defined(__x86_64__)
      _mm_lfence();
      return __rdtsc();
#else
      uint64_t ticks = 0;
      asm volatile("isb\n\tmrs %0, cntvct_el0" : "=r"(ticks) : : "memory");
      return ticks;
#endif
    }

    /// Readings of the counter and of a clock taken together
    struct Reading {
      uint64_t ticks = 0;  ///< Counter
      int64_t ns = 0;      ///< Clock, nanoseconds
    };

    /**
     * @brief Reads a clock between two reads of the counter.
     * @param clock Returns the clock in nanoseconds.
     * @return The tightest of several tries, with the counter at the middle
     * of the two reads around the clock.
     */
    template <typename ClockNs>
    Reading readTogether(ClockNs clock) noexcept {
      constexpr int kTries = 8;
      Reading best;
      auto best_width = std::numeric_limits<uint64_t>::max();
      for (int i = 0; i < kTries; ++i) {
        const auto before = orderedTicks();
        const auto ns = clock();
        const auto after = orderedTicks();
        if (after - before < best_width) {
          best_width = after - before;
          best.ticks = before + (after - before) / 2;
          best.ns = ns;
        }
      }
      return best;
    }

    /// Wall clock, nanoseconds since the epoch: the middle of the tick of
    /// system_clock read, since a reading is the start of its tick
    int64_t wallNs() noexcept {
      constexpr auto kHalfTick =
          std::chrono::duration_cast<std::chrono::nanoseconds>(
              std::chrono::system_clock::duration(1))
              .count()
          / 2;
      return std::chrono::duration_cast<std::chrono::nanoseconds>(
                 std::chrono::system_clock::now().time_since_epoch())
                 .count()
           + kHalfTick;
    }

#if defined(__linux__)
    int64_t rawNs() noexcept {
      timespec ts{};
      clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
      constexpr int64_t kNsPerSec = 1'000'000'000;
      return static_cast<int64_t>(ts.tv_sec) * kNsPerSec + ts.tv_nsec;
    }

    /**
     * @brief Counter and CLOCK_MONOTONIC_RAW when the library is loaded.
     *
     * The rate of the counter is measured from here: by the first timestamp
     * read the span is usually long enough already, nothing to wait for.
     */
    struct LoadReading {
      std::atomic<uint64_t> ticks{0};
      std::atomic<int64_t> ns{0};  ///< Zero until taken

      LoadReading() noexcept {
        const auto reading = readTogether(rawNs);
        ticks.store(reading.ticks, std::memory_order_relaxed);
        ns.store(reading.ns, std::memory_order_release);
      }
    };
    // NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
    LoadReading load_reading;

    /**
     * @brief Measures the rate of the counter against CLOCK_MONOTONIC_RAW,
     * which runs at the rate of the hardware, not corrected.
     * @return Nanoseconds per tick, fixed point.
     */
    uint64_t measuredRate() noexcept {
      // An error of the readings within a few tens of nanoseconds makes a
      // few ppm over this span; the adjustments correct the rest
      constexpr int64_t kSpan = 10'000'000;
      Reading start;
      start.ns = load_reading.ns.load(std::memory_order_acquire);
      start.ticks = load_reading.ticks.load(std::memory_order_relaxed);
      if (start.ns == 0) {
        start = readTogether(rawNs);
      }
      const auto remaining = start.ns + kSpan - rawNs();
      if (remaining > 0) {
        std::this_thread::sleep_for(std::chrono::nanoseconds(remaining));
      }
      const auto end = readTogether(rawNs);
      using U128 = unsigned __int128;
      return static_cast<uint64_t>(
          (static_cast<U128>(end.ns - start.ns) << ClockMapping::kShift)
          / (end.ticks - start.ticks));
    }
#endif

    /**
     * @brief Gets the rate of the counter.
     * @return Nanoseconds per tick, fixed point.
     */
    uint64_t nominalRate() noexcept {
      using U128 = unsigned __int128;
#if defined(__APPLE__)
      mach_timebase_info_data_t timebase{};
      mach_timebase_info(&timebase);
      return static_cast<uint64_t>(
          (static_cast<U128>(timebase.numer) << ClockMapping::kShift)
          / timebase.denom);
#elif defined(__x86_64__)
      return measuredRate();
#else
      uint64_t frequency = 0;
      asm volatile("mrs %0, cntfrq_el0" : "=r"(frequency));
      if (frequency == 0) {
        return measuredRate();  // Not set up by the firmware
      }
      constexpr uint64_t kNsPerSec = 1'000'000'000;
      return static_cast<uint64_t>(
          (static_cast<U128>(kNsPerSec) << ClockMapping::kShift) / frequency);
#endif
    }

    /// Translation shared by all threads
    struct State {
      static constexpr int kNotStarted = 0;
      static constexpr int kStarting = 1;
      static constexpr int kReady = 2;

      std::atomic<int> phase{kNotStarted};
      std::atomic_flag adjusting{};
      ClockMapping mapping;
    };

    /// Constant-initialized: ready before any dynamic initialization
    State &state() noexcept {
      static State instance;
      return instance;
    }

    void start() noexcept {
      auto &shared = state();
      int expected = State::kNotStarted;
      if (shared.phase.compare_exchange_strong(
              expected, State::kStarting, std::memory_order_acquire)) {
        const auto rate = nominalRate();
        const auto reading = readTogether(wallNs);
        shared.mapping.start(rate, reading.ticks, reading.ns);
        shared.phase.store(State::kReady, std::memory_order_release);
        return;
      }
      while (shared.phase.load(std::memory_order_acquire) != State::kReady) {
        std::this_thread::yield();
      }
    }

  }  // namespace

  std::chrono::system_clock::time_point TickClock::toTimePoint(
      Ticks ticks) noexcept {
    if (not counterUsed()) {
      return fromWallTicks(ticks);
    }
    auto &shared = state();
    if (shared.phase.load(std::memory_order_acquire) != State::kReady) {
      start();
    }
    bool due = false;
    auto ns = shared.mapping.translate(ticks, due);
    // One thread adjusts, the others go on with the translation as it is
    if (due and not shared.adjusting.test_and_set(std::memory_order_acquire)) {
      ns = shared.mapping.translate(ticks, due);
      if (due) {
        const auto reading = readTogether(wallNs);
        shared.mapping.adjust(reading.ticks, reading.ns);
        ns = shared.mapping.translate(ticks, due);
      }
      shared.adjusting.clear(std::memory_order_release);
    }
    return std::chrono::system_clock::time_point(
        std::chrono::duration_cast<std::chrono::system_clock::duration>(
            std::chrono::nanoseconds(ns)));
  }

#if defined(__x86_64__) and not defined(__APPLE__)
  bool TickClock::kernelUsesTsc() noexcept {
    // NOLINTNEXTLINE(cppcoreguidelines-owning-memory)
    std::FILE *file = std::fopen(
        "/sys/devices/system/clocksource/clocksource0/current_clocksource",
        "r");
    if (file == nullptr) {
      return false;
    }
    std::array<char, 32> source{};
    const bool read =
        std::fgets(source.data(), static_cast<int>(source.size()), file)
        != nullptr;
    std::fclose(file);  // NOLINT(cppcoreguidelines-owning-memory)
    return read and std::strcmp(source.data(), "tsc\n") == 0;
  }
#endif

}  // namespace soralog

#endif  // SORALOG_CLOCK_COUNTER

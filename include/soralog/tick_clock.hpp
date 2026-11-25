/**
 * Copyright Soramitsu Co., 2021-2023
 * Copyright Quadrivium Co., 2023
 * All Rights Reserved
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <chrono>
#include <cstdint>

// A hardware counter is used where it is cheap to read and translated with
// 128-bit arithmetic; elsewhere the timestamp is system_clock time as is
#if defined(__SIZEOF_INT128__)  \
    and (defined(__APPLE__)     \
         or (defined(__linux__) \
             and (defined(__x86_64__) or defined(__aarch64__))))
#define SORALOG_CLOCK_COUNTER 1
#else
#define SORALOG_CLOCK_COUNTER 0
#endif

#if SORALOG_CLOCK_COUNTER
#if defined(__APPLE__)
#include <mach/mach_time.h>
#elif defined(__x86_64__)
#include <x86intrin.h>
#endif
#endif

namespace soralog {

  /**
   * @class TickClock
   * @brief Timestamps of events: taken by producers at the cost of reading a
   * counter, translated into system_clock time when read.
   *
   * The counter is mach_continuous_time() on macOS (it goes on while the
   * system sleeps, as the wall clock does); the TSC on Linux x86-64 when the
   * kernel keeps time by it; the generic timer on Linux AArch64. Elsewhere,
   * and on x86-64 with another clock source, ticks are system_clock time.
   *
   * The translation keeps close to system_clock: it follows its rate and the
   * corrections of it, and is never set back by them, except when the wall
   * clock itself is set; see toTimePoint().
   */
  class TickClock final {
   public:
    /// Counter value
    using Ticks = uint64_t;

    /**
     * @brief Reads the counter.
     *
     * The counter is read after the preceding instructions are done, as the
     * system clocks read it: otherwise the read may run ahead of the claim of
     * the slot, and events of different threads get timestamps out of the
     * order of the queue.
     *
     * @return Current ticks.
     */
    static Ticks ticks() noexcept {
#if SORALOG_CLOCK_COUNTER
#if defined(__APPLE__)
      return mach_continuous_time();
#elif defined(__x86_64__)
      if (counterUsed()) {
        _mm_lfence();
        return __rdtsc();
      }
      return wallTicks();
#else
      Ticks ticks = 0;
      asm volatile("isb\n\tmrs %0, cntvct_el0" : "=r"(ticks) : : "memory");
      return ticks;
#endif
#else
      return wallTicks();
#endif
    }

    /**
     * @brief Translates ticks into system_clock time.
     *
     * Safe to call from any thread. The translation is adjusted to
     * system_clock about once a second, by the caller that comes across
     * ticks past the due time; an error of the translation within a
     * millisecond is spread over the next seconds, a larger one means the
     * wall clock has been set and is followed at once.
     *
     * @param ticks Ticks returned by ticks().
     * @return Time point of the ticks.
     */
#if SORALOG_CLOCK_COUNTER
    static std::chrono::system_clock::time_point toTimePoint(
        Ticks ticks) noexcept;
#else
    static std::chrono::system_clock::time_point toTimePoint(
        Ticks ticks) noexcept {
      return fromWallTicks(ticks);
    }
#endif

    /**
     * @brief Tells whether ticks are counter ticks or system_clock time.
     * @return True if ticks() reads the counter.
     */
    static bool counterUsed() noexcept {
#if SORALOG_CLOCK_COUNTER and defined(__x86_64__) and not defined(__APPLE__)
      // Decided once: the ticks of all events must be of the same kind
      static const bool used = kernelUsesTsc();
      return used;
#else
      return SORALOG_CLOCK_COUNTER != 0;
#endif
    }

   private:
    static Ticks wallTicks() noexcept {
      return static_cast<Ticks>(
          std::chrono::system_clock::now().time_since_epoch().count());
    }

    static std::chrono::system_clock::time_point fromWallTicks(
        Ticks ticks) noexcept {
      return std::chrono::system_clock::time_point(
          std::chrono::system_clock::duration(
              static_cast<std::chrono::system_clock::rep>(ticks)));
    }

#if SORALOG_CLOCK_COUNTER and defined(__x86_64__) and not defined(__APPLE__)
    /**
     * @brief Tells whether the kernel keeps time by the TSC: only then it
     * runs at a constant rate and is synchronized between cores.
     * @return True if the current clock source is "tsc".
     */
    static bool kernelUsesTsc() noexcept;
#endif
  };

}  // namespace soralog

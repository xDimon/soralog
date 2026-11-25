/**
 * Copyright Soramitsu Co., 2021-2023
 * Copyright Quadrivium Co., 2023
 * All Rights Reserved
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <atomic>
#include <cstdint>

namespace soralog::detail {

  /**
   * @class ClockMapping
   * @brief Translation of counter ticks into nanoseconds of system_clock time,
   * kept close to it by readings of both clocks taken together.
   *
   * The translation is piecewise linear and continuous. Each adjustment
   * starts a piece at the value the translation has at that moment, so the
   * translation is never set back by an adjustment. From there it runs at a
   * rate that closes the error found by the adjustment over the window, then
   * at the rate of the wall clock against the counter; before the start of
   * the piece it goes on at the slope the translation had there. Values are
   * fixed point with kShift fraction bits: a piece starts exactly where the
   * previous one has got to, and the result is the floor of a non-decreasing
   * function. An error beyond kStepLimit means the wall clock has been set:
   * the translation then follows it at once.
   *
   * The parameters are published as a seqlock of two copies: a reader reads
   * the copy that is not being written, so it never waits for the writer,
   * and retries only if the copy has changed meanwhile.
   *
   * translate() may run in any thread. start() runs once, before anything
   * else; adjust() runs in one thread at a time, ordered with the previous
   * call by the caller.
   */
  class ClockMapping final {
   public:
    /// Fraction bits of the fixed point values
    static constexpr unsigned kShift = 32;
    /// Time between adjustments, nanoseconds
    static constexpr int64_t kInterval = 1'000'000'000;
    /// Time over which an error is closed: the next adjustment comes before
    /// it ends, while the translation still runs at the closing rate
    static constexpr int64_t kWindow = 2 * kInterval;
    /// Largest error that is closed gradually, nanoseconds
    static constexpr int64_t kStepLimit = 1'000'000;

    /// Parameters of the translation; rates are in nanoseconds per tick,
    /// fixed point
    struct Params {
      uint64_t base_ticks = 0;  ///< Ticks at the start of the piece
      int64_t base_ns = 0;      ///< Value there, whole nanoseconds
      uint64_t base_frac = 0;   ///< Value there, fraction of a nanosecond
      uint64_t back_rate = 0;   ///< Slope before the start of the piece
      uint64_t slew_rate = 0;   ///< Slope within the window
      uint64_t window = 0;      ///< Window, ticks
      uint64_t rate = 0;        ///< Slope after the window
    };

    /**
     * @brief Sets up the translation by the first reading of both clocks.
     * @param rate Nominal rate of the counter, nanoseconds per tick in fixed
     * point.
     * @param ticks Counter at the reading.
     * @param ns Wall clock at the reading, nanoseconds since the epoch.
     */
    void start(uint64_t rate, uint64_t ticks, int64_t ns) noexcept {
      last_ticks_ = ticks;
      last_ns_ = ns;
      publish(piece(ticks, toFixed(ns), rate, 0, rate));
    }

    /**
     * @brief Translates ticks into nanoseconds since the epoch.
     * @param ticks Counter value.
     * @param due Set to true if an adjustment is due at these ticks.
     * @return Nanoseconds since the epoch.
     */
    int64_t translate(uint64_t ticks, bool &due) const noexcept {
      const auto params = load();
      const auto since = ticks - params.base_ticks;
      due = static_cast<int64_t>(since) >= 0 and since >= params.window / 2;
      return static_cast<int64_t>(valueAt(params, ticks) >> kShift);
    }

    /**
     * @brief Adjusts the translation by a reading of both clocks.
     * @param ticks Counter at the reading.
     * @param ns Wall clock at the reading, nanoseconds since the epoch.
     */
    void adjust(uint64_t ticks, int64_t ns) noexcept {
      const auto &current = current_;
      const auto at = valueAt(current, ticks);
      const auto error = toFixed(ns) - at;
      const auto slope = slopeAt(current, ticks);
      const auto ticks_elapsed = static_cast<int64_t>(ticks - last_ticks_);
      const auto ns_elapsed = ns - last_ns_;
      last_ticks_ = ticks;
      last_ns_ = ns;

      constexpr auto limit = static_cast<I128>(kStepLimit) << kShift;
      if (error > limit or error < -limit) {
        publish(piece(ticks, toFixed(ns), slope, 0, current.rate));
        return;
      }

      // The rate of the wall clock against the counter since the previous
      // reading: it follows corrections of the wall clock by its rate at
      // once, and replaces the nominal rate at the first adjustment. Jitter
      // of the readings makes about a ppm at most over this span
      auto rate = current.rate;
      if (ticks_elapsed > 0 and ns_elapsed >= kInterval / 2) {
        rate = static_cast<uint64_t>((static_cast<U128>(ns_elapsed) << kShift)
                                     / static_cast<U128>(ticks_elapsed));
      }
      publish(piece(ticks, at, slope, error, rate));
    }

    /**
     * @brief Gets the current parameters.
     * @return Parameters as published last.
     */
    Params load() const noexcept {
      while (true) {
        const auto seq = seq_.load(std::memory_order_acquire);
        const auto &copy = copyFor(seq);
        Params params;
        params.base_ticks = copy.base_ticks.load(std::memory_order_relaxed);
        params.base_ns = copy.base_ns.load(std::memory_order_relaxed);
        params.base_frac = copy.base_frac.load(std::memory_order_relaxed);
        params.back_rate = copy.back_rate.load(std::memory_order_relaxed);
        params.slew_rate = copy.slew_rate.load(std::memory_order_relaxed);
        params.window = copy.window.load(std::memory_order_relaxed);
        params.rate = copy.rate.load(std::memory_order_relaxed);
        // Pairs with the fences of publish(): if any value read is from a
        // write after a fence there, the sequence read below is changed
        std::atomic_thread_fence(std::memory_order_acquire);
        if (seq_.load(std::memory_order_relaxed) == seq) {
          return params;
        }
      }
    }

   private:
    using I128 = __int128;
    using U128 = unsigned __int128;

    struct Copy {
      std::atomic<uint64_t> base_ticks{0};
      std::atomic<int64_t> base_ns{0};
      std::atomic<uint64_t> base_frac{0};
      std::atomic<uint64_t> back_rate{0};
      std::atomic<uint64_t> slew_rate{0};
      std::atomic<uint64_t> window{0};
      std::atomic<uint64_t> rate{0};
    };

    static I128 toFixed(int64_t ns) noexcept {
      return static_cast<I128>(ns) * (static_cast<I128>(1) << kShift);
    }

    /// Value of the translation at the ticks, fixed point
    static I128 valueAt(const Params &params, uint64_t ticks) noexcept {
      const auto since = ticks - params.base_ticks;
      auto value = toFixed(params.base_ns) + params.base_frac;
      if (static_cast<int64_t>(since) < 0) {
        value +=
            static_cast<I128>(static_cast<int64_t>(since)) * params.back_rate;
      } else if (since < params.window) {
        value += static_cast<I128>(since) * params.slew_rate;
      } else {
        value += (static_cast<I128>(params.window) * params.slew_rate)
               + (static_cast<I128>(since - params.window) * params.rate);
      }
      return value;
    }

    /// Slope of the translation at the ticks
    static uint64_t slopeAt(const Params &params, uint64_t ticks) noexcept {
      const auto since = ticks - params.base_ticks;
      if (static_cast<int64_t>(since) < 0) {
        return params.back_rate;
      }
      if (since < params.window) {
        return params.slew_rate;
      }
      return params.rate;
    }

    /**
     * @brief Makes a piece of the translation.
     * @param ticks Start of the piece.
     * @param value Value there, fixed point.
     * @param back_rate Slope before the start.
     * @param error Error to close over the window, fixed point.
     * @param rate Rate of the wall clock against the counter.
     * @return Parameters of the piece.
     */
    static Params piece(uint64_t ticks,
                        I128 value,
                        uint64_t back_rate,
                        I128 error,
                        uint64_t rate) noexcept {
      Params params;
      params.base_ticks = ticks;
      params.base_ns = static_cast<int64_t>(value >> kShift);
      params.base_frac =
          static_cast<uint64_t>(value & ((static_cast<I128>(1) << kShift) - 1));
      params.back_rate = back_rate;
      params.window =
          static_cast<uint64_t>((static_cast<U128>(kWindow) << kShift) / rate);
      params.slew_rate = static_cast<uint64_t>(
          static_cast<I128>(rate) + error / static_cast<I128>(params.window));
      params.rate = rate;
      return params;
    }

    static void write(Copy &copy, const Params &params) noexcept {
      copy.base_ticks.store(params.base_ticks, std::memory_order_relaxed);
      copy.base_ns.store(params.base_ns, std::memory_order_relaxed);
      copy.base_frac.store(params.base_frac, std::memory_order_relaxed);
      copy.back_rate.store(params.back_rate, std::memory_order_relaxed);
      copy.slew_rate.store(params.slew_rate, std::memory_order_relaxed);
      copy.window.store(params.window, std::memory_order_relaxed);
      copy.rate.store(params.rate, std::memory_order_relaxed);
    }

    void publish(const Params &params) noexcept {
      current_ = params;
      const auto seq = seq_.load(std::memory_order_relaxed);
      // Readers follow the parity of the sequence to a copy. Each store of the
      // sequence releases the writes of the copy it turns readers to; the
      // fence after it orders it before the writes of the copy they leave, so
      // a reader still reading that copy sees the sequence changed.
      // Readers turn to the other copy while this one is written...
      seq_.store(seq + 1, std::memory_order_release);
      std::atomic_thread_fence(std::memory_order_release);
      write(copyFor(seq), params);
      // ...then back to the copy just written, while the other one is
      seq_.store(seq + 2, std::memory_order_release);
      std::atomic_thread_fence(std::memory_order_release);
      write(copyFor(seq + 1), params);
    }

    /// The copy readers read at the sequence
    const Copy &copyFor(uint64_t seq) const noexcept {
      return (seq % 2) == 0 ? copy0_ : copy1_;
    }

    Copy &copyFor(uint64_t seq) noexcept {
      return (seq % 2) == 0 ? copy0_ : copy1_;
    }

    std::atomic<uint64_t> seq_{0};  ///< Even: copy0_ is read, odd: copy1_
    Copy copy0_;                    ///< Published parameters
    Copy copy1_;                    ///< Published parameters

    // Used by start() and adjust() only
    Params current_{};         ///< Parameters as published last
    uint64_t last_ticks_ = 0;  ///< Counter at the last reading
    int64_t last_ns_ = 0;      ///< Wall clock at the last reading
  };

}  // namespace soralog::detail

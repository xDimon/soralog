/**
 * Copyright Soramitsu Co., 2021-2023
 * Copyright Quadrivium Co., 2023
 * All Rights Reserved
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <string_view>

#include <fmt/format.h>
#include <fmt/ostream.h>

#include <soralog/internals.hpp>
#include <soralog/level.hpp>
#include <soralog/sink.hpp>
#include <soralog/source_location.hpp>
#include <soralog/tick_clock.hpp>
#include <soralog/util.hpp>

// <windows.h> defines macros ERROR and IGNORE, named like values used here:
// hide them for this header and restore after, whatever the include order
#pragma push_macro("ERROR")
#pragma push_macro("IGNORE")
#undef ERROR
#undef IGNORE

/**
 * @brief Defines the Event class, which represents a single logging event.
 *
 * The `Event` class stores information about a log entry, including its
 * timestamp, severity level, associated logger name, thread information,
 * and the formatted log message. The class is optimized for fast log
 * creation and retrieval.
 */

namespace soralog {

  /**
   * @class Event
   * @brief Represents a single log event.
   *
   * This class holds details of a log event, including:
   * - Timestamp of when the event occurred.
   * - Log level (e.g., INFO, ERROR).
   * - Logger name that generated the event.
   * - Thread number and optional thread name.
   * - Formatted log message with limited storage.
   */
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init,hicpp-member-init)
  class Event final {
   public:
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init,hicpp-member-init)
    Event() = default;
    Event(Event &&) noexcept = delete;
    Event(const Event &) = delete;
    ~Event() = default;
    Event &operator=(Event &&) noexcept = delete;
    Event &operator=(const Event &) = delete;

    /**
     * @brief Constructs an event with formatted message data.
     * @tparam ThreadInfoType Type indicating thread info inclusion.
     * @tparam Format Type of the format string.
     * @tparam Args Types of formatting arguments.
     * @param name Logger name.
     * @param thread_info_type Specifies whether thread ID or name is stored.
     * @param level Severity level of the log event.
     * @param location Place of the logging call, or nullptr if the call did
     * not give it. The event keeps a copy of it, but not of the name of the
     * file: that one must be in static storage, as __FILE__ and
     * std::source_location::file_name() are.
     * @param format Format string for the log message.
     * @param max_message_length Maximum message length allowed.
     * @param args Arguments for formatting the log message.
     */
    template <typename ThreadInfoType, typename Format, typename... Args>
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init,hicpp-member-init)
    Event(std::string_view name,
          ThreadInfoType thread_info_type,
          Level level,
          const SourceLocation *location,
          const Format &format,
          size_t max_message_length,
          const Args &...args)
        : ticks_(TickClock::ticks()), level_(level) {
      if (location != nullptr) {
        location_file_ = location->file.data();
        location_file_size_ = static_cast<uint16_t>(std::min<size_t>(
            location->file.size(), std::numeric_limits<uint16_t>::max()));
        location_line_ = location->line;
      }
      // Capture thread information based on the logging configuration
      switch (thread_info_type) {
        case ThreadInfoType::NAME:
          util::getThreadName(thread_name_);
          thread_name_size_ = ::strnlen(thread_name_.data(), 15);
          [[fallthrough]];
        case ThreadInfoType::ID:
          thread_number_ = util::getThreadNumber();
          [[fallthrough]];
        default:
          break;
      }

      try {
        message_size_ = ::fmt::vformat_to_n(
                            message_data_,
                            max_message_length,
                            detail::compile_string_to_view(format),
                            ::fmt::make_format_args(args...))
                            .size;
      } catch (const std::exception &exception) {
        message_size_ = fmt::format_to_n(message_data_,
                                         max_message_length,
                                         "Format error: {}; Format: {}",
                                         exception.what(),
                                         format)
                            .size;
        name = "Soralog";
        level_ = Level::ERROR;
      }

      // Ensure message does not exceed allowed length
      message_size_ = std::min(max_message_length, message_size_);
      name_size_ = std::min(name.size(), name_.size());
      std::copy_n(name.begin(), name_size_, name_.begin());
    }

    /**
     * @brief Gets the timestamp when the event occurred.
     *
     * The event keeps the ticks of TickClock, which are cheap to take; they are
     * translated into system_clock time here, see TickClock::toTimePoint().
     *
     * @return Timestamp of the event.
     */
    std::chrono::system_clock::time_point timestamp() const noexcept {
      return TickClock::toTimePoint(ticks_);
    };

    /**
     * @brief Gets the thread number where the event was created.
     * @return Thread number.
     */
    size_t thread_number() const noexcept {
      return thread_number_;
    }

    /**
     * @brief Gets the thread name if available.
     * @return Thread name or empty string if not stored.
     */
    std::string_view thread_name() const noexcept {
      return {thread_name_.data(), thread_name_size_};
    }

    /**
     * @brief Gets the name of the logger that created this event.
     * @return Logger name.
     */
    std::string_view name() const noexcept {
      return {name_.data(), name_size_};
    }

    /**
     * @brief Gets the log level of the event.
     * @return Event's log level.
     */
    Level level() const noexcept {
      return level_;
    }

    /**
     * @brief Gets the place of the logging call, if the call gave it.
     * @return The place, or nothing: the logging macros give it, except
     * SL_ASSERT, which puts it into its message; logger methods give none.
     */
    std::optional<SourceLocation> location() const noexcept {
      if (location_file_ == nullptr) {
        return std::nullopt;
      }
      return SourceLocation{.file = {location_file_, location_file_size_},
                            .line = location_line_};
    }

    /**
     * @brief Gets the formatted message of the event.
     * @return Log message.
     */
    std::string_view message() const noexcept {
      return {message_data_, message_size_};
    }

    /**
     * @struct Order
     * @brief Order of the events of different threads in an event queue: by
     * the ticks of TickClock, taken in the same way by all threads, so the
     * order of the ticks is the order of the times written. See PerThreadRings.
     */
    struct Order {
      /// Key of an event.
      static int64_t key(const Event &event) noexcept {
        return static_cast<int64_t>(event.ticks_);
      }

      /// Key of an event created now.
      static int64_t now() noexcept {
        return static_cast<int64_t>(TickClock::ticks());
      }

      /// Difference of keys spanning the given time.
      static int64_t span(std::chrono::microseconds time) noexcept {
        return static_cast<int64_t>(static_cast<double>(time.count()) * 1e3
                                    / nsPerTick());
      }

      /// Time spanned by the given difference of keys.
      static std::chrono::nanoseconds time(int64_t span) noexcept {
        return std::chrono::nanoseconds(
            static_cast<int64_t>(static_cast<double>(span) * nsPerTick()));
      }

     private:
      /// Nanoseconds per tick, as TickClock translates ticks into time
      static double nsPerTick() noexcept {
        static const double rate = [] {
          constexpr TickClock::Ticks kSpan = TickClock::Ticks{1} << 30;
          const auto from = TickClock::ticks();
          const auto spanned = TickClock::toTimePoint(from + kSpan)
                             - TickClock::toTimePoint(from);
          return static_cast<double>(
                     std::chrono::duration_cast<std::chrono::nanoseconds>(
                         spanned)
                         .count())
               / static_cast<double>(kSpan);
        }();
        return rate;
      }
    };

   private:
    TickClock::Ticks ticks_;            ///< Event timestamp, TickClock ticks.
    size_t thread_number_ = 0;          ///< Thread number of event origin.
    std::array<char, 16> thread_name_;  ///< Thread name.
    size_t thread_name_size_ = 0;       ///< Thread name size.
    std::array<char, 32> name_;         ///< Logger name.
    size_t name_size_;                  ///< Logger name size.
    // Place of the call: the name of the file, in static storage, or nullptr,
    // and the line; next to the level, in what would be its padding
    const char *location_file_ = nullptr;  ///< Name of the file of the call.
    uint32_t location_line_ = 0;           ///< Line of the call.
    uint16_t location_file_size_ = 0;      ///< Length of the name of the file.
    Level level_ = Level::OFF;             ///< Log level of the event.

    // Pointer to message storage inside the object
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast,cppcoreguidelines-pro-bounds-pointer-arithmetic)
    char *const message_data_ = reinterpret_cast<char *>(this) + sizeof(*this);
    size_t message_size_;  ///< Length of the log message.
  };

}  // namespace soralog

#pragma pop_macro("IGNORE")
#pragma pop_macro("ERROR")

/**
 * Copyright Soramitsu Co., 2021-2023
 * Copyright Quadrivium Co., 2023
 * All Rights Reserved
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <soralog/logger.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

/**
 * @file macro.hpp
 * @brief Logging macros for different log levels.
 *
 * This file defines a set of convenience macros for logging messages with
 * automatic log level checking.
 *
 * The macros forward the provided format and arguments to the underlying
 * logger implementation. The handling of format types (string literals,
 * std::string, std::string_view, C-strings) is the logger's.
 *
 * A format written as a string literal is checked against the arguments at
 * compile time, as `fmt::format()` checks its format: a wrong placeholder or
 * a missing argument fails the build. Formats kept in variables or built at
 * run time are not checked; an error in them is reported in the logged line.
 * The check is turned off by defining `SORALOG_NO_FORMAT_CHECK`.
 *
 * Optionally, trace and debug logging can be disabled at compile time using:
 * - `WITHOUT_TRACE_LOG_LEVEL`
 * - `WITHOUT_DEBUG_LOG_LEVEL`
 */

/**
 * @brief Whether a format, or the first of a message, is checked: a string
 * literal, as its type and its spelling tell. As a value of std::true_type or
 * std::false_type, the first argument of the call that logs: the call takes
 * a literal format as `fmt::format_string` of its arguments, and fmt checks
 * it when the code compiles. Nothing is evaluated for the check: the
 * arguments are evaluated once, by the call itself.
 *
 * With `SORALOG_NO_FORMAT_CHECK` nothing is checked.
 */
#ifndef SORALOG_NO_FORMAT_CHECK
#define _SL_IS_FORMAT_LITERAL(FMT)                         \
  (soralog::detail::is_const_char_array_v<decltype((FMT))> \
   and soralog::detail::is_string_literal_spelling(#FMT))
#define _SL_FORMAT_KIND(FMT) \
  std::bool_constant<_SL_IS_FORMAT_LITERAL(FMT)> {}
#define _SL_MESSAGE_KIND(...)                                          \
  std::bool_constant<(                                                 \
      soralog::detail::is_const_char_array_v<                          \
          decltype(soralog::detail::first_of(_SL_FIRST(__VA_ARGS__)))> \
      and soralog::detail::is_string_literal_spelling("" #__VA_ARGS__))> {}
#else
#define _SL_IS_FORMAT_LITERAL(FMT) false
#define _SL_FORMAT_KIND(FMT) \
  std::false_type {}
#define _SL_MESSAGE_KIND(...) \
  std::false_type {}
#endif

// The first of the arguments, or nothing if there are none
#define _SL_EXPAND(X) X
#define _SL_FIRST_(FIRST, ...) FIRST
#define _SL_FIRST(...) _SL_EXPAND(_SL_FIRST_(__VA_ARGS__, _sl_none))

namespace soralog::detail {

  /// No message: what first_of() names without arguments
  struct NoMessage {};

  /// Declared only: names the type of the first of a message in decltype()
  NoMessage first_of();

  template <typename First>
  const First &first_of(const First &first);

  /// A checked literal format as a view, for the call that logs it
  template <typename... Args>
  constexpr std::string_view format_view(
      fmt::format_string<const Args &...> format) {
    return {format.get().data(), format.get().size()};
  }

  /**
   * @brief What `->` reaches through a logger handle: the pointer itself, or
   * what its operator-> gives, followed on. For types only; not
   * std::to_address, whose libstdc++ 10 fails to compile for a handle with
   * operator-> and no element_type instead of falling back to operator->.
   */
  template <typename Handle>
  decltype(auto) arrow_target(Handle &&handle) {
    if constexpr (std::is_pointer_v<std::remove_cvref_t<Handle>>) {
      return std::forward<Handle>(handle);
    } else {
      return arrow_target(std::forward<Handle>(handle).operator->());
    }
  }

  /**
   * @brief Logs with the place of the call if the logger takes it, as
   * soralog::Logger does, and without it otherwise: the macros work with any
   * type that has level() and log(level, format, args...), reached by `->`.
   */
  template <typename Log, typename Format, typename... Args>
  void log_at(std::false_type,
              Log &&log,
              const SourceLocation &location,
              Level level,
              const Format &format,
              const Args &...args) {
    using Target = std::remove_cvref_t<decltype(*arrow_target(log))>;
    if constexpr (std::is_same_v<Target, Logger>) {
      std::forward<Log>(log)->log(location, level, format, args...);
    } else {
      std::forward<Log>(log)->log(level, format, args...);
    }
  }

  /**
   * @brief Logs a literal format of a plain logging macro: given twice, as
   * `fmt::format_string`, which checks it, and as the array, which goes on
   * as it is, its length known at compile time. A literal is evaluated twice
   * at no cost; a view of the checked format would cost the call a copy.
   */
  template <typename Log, size_t N, typename... Args>
  void log_literal(std::true_type,
                   Log &&log,
                   const SourceLocation &location,
                   Level level,
                   fmt::format_string<const Args &...>,
                   const char (&format)[N],  // NOLINT(*-avoid-c-arrays)
                   const Args &...args) {
    log_at(std::false_type{},
           std::forward<Log>(log),
           location,
           level,
           format,
           args...);
  }

  /// Not a literal: never called, the branch of the macro with it is
  /// discarded; it only has to compile
  template <typename Log, typename... Any>
  void log_literal(
      std::false_type, Log &&, const SourceLocation &, Level, const Any &...) {}

}  // namespace soralog::detail

/**
 * @brief Base macro that logs a message if the specified log level is enabled.
 *
 * This macro evaluates the logger expression once, compares the current
 * log level with the requested one, and forwards the call to
 * `Logger::log(...)` if logging is enabled.
 */
// do-while instead of a statement expression ({...}), which MSVC doesn't have
// NOLINTBEGIN(cppcoreguidelines-avoid-do-while)
// clang-format off: it does not break the line before ##__VA_ARGS__
#define _SL_LOG_IF_LEVEL(LOG, LVL, FMT, ...)                     \
  do {                                                           \
    auto &&_sl_log_log = (LOG);                                  \
    soralog::Level _sl_log_level = (LVL);                        \
    if (_sl_log_log->level() >= _sl_log_level) {                 \
      static constexpr auto _sl_log_location =                   \
          soralog::detail::source_location(__FILE__, __LINE__); \
      if constexpr (_SL_IS_FORMAT_LITERAL(FMT)) {                \
        soralog::detail::log_literal(_SL_FORMAT_KIND(FMT),       \
                                     _sl_log_log,                \
                                     _sl_log_location,           \
                                     _sl_log_level,              \
                                     (FMT),                      \
                                     (FMT),                      \
                                     ##__VA_ARGS__);             \
      } else {                                                   \
        soralog::detail::log_at(std::false_type{},               \
                                _sl_log_log,                     \
                                _sl_log_location,                \
                                _sl_log_level,                   \
                                (FMT),                           \
                                ##__VA_ARGS__);                  \
      }                                                          \
    }                                                            \
  } while (false)
// clang-format on
// NOLINTEND(cppcoreguidelines-avoid-do-while)

/**
 * @brief Internal logging macro.
 *
 * This macro is a thin wrapper around `_SL_LOG_IF_LEVEL` and does not
 * impose any restrictions on the format argument type.
 */
#define _SL_LOG(LOG, LVL, FMT, ...) \
  _SL_LOG_IF_LEVEL((LOG), (LVL), (FMT), ##__VA_ARGS__)

/**
 * @brief Public macro for generic logging with an explicit log level.
 */
#define SL_LOG(LOG, LVL, FMT, ...) _SL_LOG((LOG), (LVL), (FMT), ##__VA_ARGS__)

/**
 * @section Conditional Compilation for Debug and Trace Logs
 *
 * Trace and debug logging can be removed at compile time by defining:
 * - `WITHOUT_TRACE_LOG_LEVEL`
 * - `WITHOUT_DEBUG_LOG_LEVEL`
 *
 * If debug logging is disabled, trace logging is disabled automatically.
 */

#if defined(WITHOUT_DEBUG_LOG_LEVEL) and not defined(WITHOUT_TRACE_LOG_LEVEL)
// #pragma message, not #warning: MSVC has no #warning
#pragma message( \
    "Trace log level has been disabled because debug log level is off")
#define WITHOUT_TRACE_LOG_LEVEL
#endif

/**
 * @section Logging Macros by Level
 *
 * The following macros log messages at fixed log levels.
 * They perform a runtime log level check and forward the call to the logger.
 */

#ifndef WITHOUT_TRACE_LOG_LEVEL
#define SL_TRACE(LOG, FMT, ...) \
  _SL_LOG((LOG), soralog::Level::TRACE, (FMT), ##__VA_ARGS__)
#else
#define SL_TRACE(LOG, FMT, ...)
#endif

#ifndef WITHOUT_DEBUG_LOG_LEVEL
#define SL_DEBUG(LOG, FMT, ...) \
  _SL_LOG((LOG), soralog::Level::DEBUG, (FMT), ##__VA_ARGS__)
#else
#define SL_DEBUG(LOG, FMT, ...)
#endif

#define SL_VERBOSE(LOG, FMT, ...) \
  _SL_LOG((LOG), soralog::Level::VERBOSE, (FMT), ##__VA_ARGS__)

#define SL_INFO(LOG, FMT, ...) \
  _SL_LOG((LOG), soralog::Level::INFO, (FMT), ##__VA_ARGS__)

#define SL_WARN(LOG, FMT, ...) \
  _SL_LOG((LOG), soralog::Level::WARN, (FMT), ##__VA_ARGS__)

// Not Level::ERROR: ERROR may be a macro of <windows.h> in user code
#define SL_ERROR(LOG, FMT, ...) \
  _SL_LOG((LOG), soralog::detail::level_error, (FMT), ##__VA_ARGS__)

#define SL_CRITICAL(LOG, FMT, ...) \
  _SL_LOG((LOG), soralog::Level::CRITICAL, (FMT), ##__VA_ARGS__)

#define SL_FATAL(LOG, FMT, ...) \
  _SL_LOG((LOG), soralog::Level::FATAL, (FMT), ##__VA_ARGS__)

namespace soralog::detail {

  /// A message inside a line: of a failed assertion, or of a rate-limited
  /// call followed by the number of calls suppressed. Formatted with the
  /// line, as an argument of it, so that an error in a format built at run
  /// time is reported in the line, as for any other message.
  template <typename Format, typename... Args>
  struct NestedMessage {
    // A view of the arguments of a call, for as long as the call lasts
    // NOLINTNEXTLINE(cppcoreguidelines-avoid-const-or-ref-data-members)
    const Format &format;
    std::tuple<const Args &...> args;
  };

  template <typename Format, typename... Args>
  NestedMessage<Format, Args...> nested_message(const Format &format,
                                                const Args &...args) {
    return {format, {args...}};
  }

  /**
   * @brief Logs a failed assertion and, at the FATAL level, aborts.
   *
   * The line is "Assertion failed: <condition> (<file>:<line>)", followed by
   * ": <message>" if a message is given. It is logged only if the level of
   * the logger allows it; a FATAL assertion aborts the process in any case.
   */
  template <typename Log, typename... Message>
  void assertion_failed(std::false_type,
                        Log &&log,
                        Level level,
                        std::string_view condition,
                        std::string_view file,
                        int line,
                        const Message &...message) {
    if (log->level() >= level) {
      if constexpr (sizeof...(Message) == 0) {
        std::forward<Log>(log)->log(level,
                                    "Assertion failed: {} ({}:{})",
                                    condition,
                                    file_name(file),
                                    line);
      } else {
        std::forward<Log>(log)->log(level,
                                    "Assertion failed: {} ({}:{}): {}",
                                    condition,
                                    file_name(file),
                                    line,
                                    nested_message(message...));
      }
    }
    if (level == Level::FATAL) {
      std::abort();
    }
  }

  /// A message with a literal format: checked by the type of its parameter
  template <typename Log, typename... Args>
  void assertion_failed(std::true_type,
                        Log &&log,
                        Level level,
                        std::string_view condition,
                        std::string_view file,
                        int line,
                        fmt::format_string<const Args &...> format,
                        const Args &...args) {
    assertion_failed(std::false_type{},
                     std::forward<Log>(log),
                     level,
                     condition,
                     file,
                     line,
                     format_view<Args...>(format),
                     args...);
  }

}  // namespace soralog::detail

template <typename Format, typename... Args>
struct fmt::formatter<soralog::detail::NestedMessage<Format, Args...>> {
  constexpr auto parse(fmt::format_parse_context &context) {
    return context.begin();
  }

  // An error in a format built at run time is written in place of the
  // message, with that format: the rest of the line - the condition and the
  // place of an assertion, the count of a rate-limited call - is kept
  auto format(const soralog::detail::NestedMessage<Format, Args...> &message,
              fmt::format_context &context) const {
    // Formatted aside first: a failure halfway leaves nothing in the line
    auto format = soralog::detail::compile_string_to_view(message.format);
    fmt::memory_buffer buffer;
    try {
      std::apply(
          [&](const auto &...args) {
            fmt::vformat_to(
                fmt::appender(buffer), format, fmt::make_format_args(args...));
          },
          message.args);
    } catch (const std::exception &exception) {
      return fmt::format_to(context.out(),
                            "Format error: {}; Format: {}",
                            exception.what(),
                            format);
    }
    return std::copy_n(buffer.data(), buffer.size(), context.out());
  }
};

// Levels of SL_ASSERT, by their bare names. The name is pasted, not expanded:
// SL_ASSERT(log, ERROR, ...) works after <windows.h> defines ERROR.
#define _SL_ASSERT_LEVEL_TRACE soralog::Level::TRACE
#define _SL_ASSERT_LEVEL_DEBUG soralog::Level::DEBUG
#define _SL_ASSERT_LEVEL_VERBOSE soralog::Level::VERBOSE
#define _SL_ASSERT_LEVEL_INFO soralog::Level::INFO
#define _SL_ASSERT_LEVEL_WARN soralog::Level::WARN
#define _SL_ASSERT_LEVEL_ERROR soralog::detail::level_error
#define _SL_ASSERT_LEVEL_CRITICAL soralog::Level::CRITICAL
#define _SL_ASSERT_LEVEL_FATAL soralog::Level::FATAL

/**
 * @brief Checks a condition, in every build; if it is false, logs it.
 *
 * `SL_ASSERT(logger, LEVEL, condition)` or
 * `SL_ASSERT(logger, LEVEL, condition, format, args...)`: the order of the
 * other macros - logger, level, then what is logged. LEVEL is a bare name:
 * TRACE, DEBUG, VERBOSE, INFO, WARN, ERROR, CRITICAL or FATAL.
 *
 * The condition is evaluated once, whatever the level of the logger. If it
 * is false, the line "Assertion failed: <condition> (<file>:<line>)" is
 * logged at LEVEL, followed by ": <message>" if a message is given; the
 * message is formatted only then, and a literal format of it is checked at
 * compile time, as for the other macros. At FATAL the process is aborted
 * after the line, even if the logger is turned off: a false condition there
 * means the program cannot go on. A condition with a comma outside
 * parentheses (in template arguments, braces or brackets too) must be put
 * in parentheses, as for `assert`.
 */
// NOLINTBEGIN(cppcoreguidelines-avoid-do-while)
// clang-format off: it does not break the line before ##__VA_ARGS__
#define SL_ASSERT(LOG, LEVEL, COND, ...)                         \
  do {                                                           \
    if (not static_cast<bool>(COND)) [[unlikely]] {              \
      soralog::detail::assertion_failed(_SL_MESSAGE_KIND(__VA_ARGS__), \
                                        (LOG),                   \
                                        _SL_ASSERT_LEVEL_##LEVEL, \
                                        #COND,                   \
                                        __FILE__,                \
                                        __LINE__,                \
                                        ##__VA_ARGS__);          \
    }                                                            \
  } while (false)
// clang-format on
// NOLINTEND(cppcoreguidelines-avoid-do-while)

namespace soralog::detail {

  /**
   * @brief State of a call site logging at most once per interval: one for
   * all the threads, in static storage of the macro.
   */
  struct RateLimit {
    /// steady_clock time, ns, from which the next line may go
    std::atomic<int64_t> next{0};
    /// Calls suppressed since the last line
    std::atomic<uint64_t> suppressed{0};

    /**
     * @brief Decides whether a call at the time `now` logs.
     * @return The number of calls suppressed before it if it logs, nothing
     * if it is suppressed. Of the threads calling at once after an interval,
     * one logs.
     */
    std::optional<uint64_t> take(int64_t now, int64_t interval) noexcept {
      auto next_time = next.load(std::memory_order_relaxed);
      if (now >= next_time
          and next.compare_exchange_strong(
              next_time, now + interval, std::memory_order_relaxed)) {
        return suppressed.exchange(0, std::memory_order_relaxed);
      }
      suppressed.fetch_add(1, std::memory_order_relaxed);
      return std::nullopt;
    }

    template <typename Rep, typename Period>
    std::optional<uint64_t> take(
        std::chrono::duration<Rep, Period> interval) noexcept {
      using std::chrono::duration_cast;
      using std::chrono::nanoseconds;
      return take(duration_cast<nanoseconds>(
                      std::chrono::steady_clock::now().time_since_epoch())
                      .count(),
                  duration_cast<nanoseconds>(interval).count());
    }
  };

  /// State of a call site logging every n-th call, the first one included
  struct EveryN {
    std::atomic<uint64_t> calls{0};

    bool take(uint64_t n) noexcept {
      return calls.fetch_add(1, std::memory_order_relaxed) % (n ? n : 1) == 0;
    }
  };

  /// State of a call site logging the first call only
  struct Once {
    std::atomic_bool done{false};

    bool take() noexcept {
      return not done.load(std::memory_order_relaxed)
         and not done.exchange(true, std::memory_order_relaxed);
    }
  };

  /// Logs a call of a rate-limited site: as it is if nothing was suppressed
  /// before it, with " (+N suppressed)" after the message otherwise.
  template <typename Log, typename Format, typename... Args>
  void log_limited(std::false_type,
                   Log &&log,
                   const SourceLocation &location,
                   Level level,
                   uint64_t suppressed,
                   const Format &format,
                   const Args &...args) {
    if (suppressed == 0) {
      log_at(std::false_type{},
             std::forward<Log>(log),
             location,
             level,
             format,
             args...);
    } else {
      log_at(std::false_type{},
             std::forward<Log>(log),
             location,
             level,
             "{} (+{} suppressed)",
             nested_message(format, args...),
             suppressed);
    }
  }

  /// A literal format: checked by the type of its parameter
  template <typename Log, typename... Args>
  void log_limited(std::true_type,
                   Log &&log,
                   const SourceLocation &location,
                   Level level,
                   uint64_t suppressed,
                   fmt::format_string<const Args &...> format,
                   const Args &...args) {
    log_limited(std::false_type{},
                std::forward<Log>(log),
                location,
                level,
                suppressed,
                format_view<Args...>(format),
                args...);
  }

}  // namespace soralog::detail

/**
 * @brief Base of the rate-limited macros: logs if the level is enabled and
 * the state of the call site lets the call go.
 *
 * The state is checked after the level: a call at a level the logger drops
 * does not count. It is one per call site, for all the threads.
 */
// NOLINTBEGIN(cppcoreguidelines-avoid-do-while)
// clang-format off: it does not break the line before ##__VA_ARGS__
#define _SL_LOG_LIMITED(LOG, LVL, STATE, TAKE, FMT, ...)               \
  do {                                                               \
    auto &&_sl_log_log = (LOG);                                      \
    soralog::Level _sl_log_level = (LVL);                            \
    if (_sl_log_log->level() >= _sl_log_level) {                     \
      static constinit soralog::detail::STATE _sl_log_state{};       \
      if (auto _sl_log_take = _sl_log_state.TAKE) {                  \
        static constexpr auto _sl_log_location =                     \
            soralog::detail::source_location(__FILE__, __LINE__);    \
        soralog::detail::log_limited(_SL_FORMAT_KIND(FMT),           \
                                     _sl_log_log,                    \
                                     _sl_log_location,               \
                                     _sl_log_level,                  \
                                     soralog::detail::suppressed_of( \
                                         _sl_log_take),              \
                                     (FMT),                          \
                                     ##__VA_ARGS__);                 \
      }                                                              \
    }                                                                \
  } while (false)
// clang-format on
// NOLINTEND(cppcoreguidelines-avoid-do-while)

namespace soralog::detail {

  /// Calls suppressed before a call that logs: counted by RateLimit only
  constexpr uint64_t suppressed_of(const std::optional<uint64_t> &taken) {
    return *taken;
  }

  constexpr uint64_t suppressed_of(bool) {
    return 0;
  }

}  // namespace soralog::detail

/**
 * @brief Logs at most once per INTERVAL from this call site, for all the
 * threads together; the next line that goes says how many were suppressed:
 * "<message> (+N suppressed)". INTERVAL is a std::chrono::duration.
 */
// clang-format off
#define SL_LOG_LIMIT(LOG, LVL, INTERVAL, FMT, ...) \
  _SL_LOG_LIMITED(                                 \
      (LOG), (LVL), RateLimit, take(INTERVAL), (FMT), ##__VA_ARGS__)
// clang-format on

/**
 * @brief Logs every N-th call from this call site, the first one included,
 * for all the threads together.
 */
#define SL_LOG_EVERY_N(LOG, LVL, N, FMT, ...) \
  _SL_LOG_LIMITED((LOG), (LVL), EveryN, take(N), (FMT), ##__VA_ARGS__)

/**
 * @brief Logs the first call from this call site only, of all the threads.
 */
#define SL_LOG_ONCE(LOG, LVL, FMT, ...) \
  _SL_LOG_LIMITED((LOG), (LVL), Once, take(), (FMT), ##__VA_ARGS__)

// The same by level; none for FATAL, whose first call aborts the process.
// Trace and debug ones are compiled out as SL_TRACE and SL_DEBUG are.

#ifndef WITHOUT_TRACE_LOG_LEVEL
#define SL_TRACE_LIMIT(LOG, INTERVAL, FMT, ...) \
  SL_LOG_LIMIT((LOG), soralog::Level::TRACE, INTERVAL, (FMT), ##__VA_ARGS__)
#define SL_TRACE_EVERY_N(LOG, N, FMT, ...) \
  SL_LOG_EVERY_N((LOG), soralog::Level::TRACE, N, (FMT), ##__VA_ARGS__)
#define SL_TRACE_ONCE(LOG, FMT, ...) \
  SL_LOG_ONCE((LOG), soralog::Level::TRACE, (FMT), ##__VA_ARGS__)
#else
#define SL_TRACE_LIMIT(LOG, INTERVAL, FMT, ...)
#define SL_TRACE_EVERY_N(LOG, N, FMT, ...)
#define SL_TRACE_ONCE(LOG, FMT, ...)
#endif

#ifndef WITHOUT_DEBUG_LOG_LEVEL
#define SL_DEBUG_LIMIT(LOG, INTERVAL, FMT, ...) \
  SL_LOG_LIMIT((LOG), soralog::Level::DEBUG, INTERVAL, (FMT), ##__VA_ARGS__)
#define SL_DEBUG_EVERY_N(LOG, N, FMT, ...) \
  SL_LOG_EVERY_N((LOG), soralog::Level::DEBUG, N, (FMT), ##__VA_ARGS__)
#define SL_DEBUG_ONCE(LOG, FMT, ...) \
  SL_LOG_ONCE((LOG), soralog::Level::DEBUG, (FMT), ##__VA_ARGS__)
#else
#define SL_DEBUG_LIMIT(LOG, INTERVAL, FMT, ...)
#define SL_DEBUG_EVERY_N(LOG, N, FMT, ...)
#define SL_DEBUG_ONCE(LOG, FMT, ...)
#endif

#define SL_VERBOSE_LIMIT(LOG, INTERVAL, FMT, ...) \
  SL_LOG_LIMIT((LOG), soralog::Level::VERBOSE, INTERVAL, (FMT), ##__VA_ARGS__)
#define SL_VERBOSE_EVERY_N(LOG, N, FMT, ...) \
  SL_LOG_EVERY_N((LOG), soralog::Level::VERBOSE, N, (FMT), ##__VA_ARGS__)
#define SL_VERBOSE_ONCE(LOG, FMT, ...) \
  SL_LOG_ONCE((LOG), soralog::Level::VERBOSE, (FMT), ##__VA_ARGS__)

#define SL_INFO_LIMIT(LOG, INTERVAL, FMT, ...) \
  SL_LOG_LIMIT((LOG), soralog::Level::INFO, INTERVAL, (FMT), ##__VA_ARGS__)
#define SL_INFO_EVERY_N(LOG, N, FMT, ...) \
  SL_LOG_EVERY_N((LOG), soralog::Level::INFO, N, (FMT), ##__VA_ARGS__)
#define SL_INFO_ONCE(LOG, FMT, ...) \
  SL_LOG_ONCE((LOG), soralog::Level::INFO, (FMT), ##__VA_ARGS__)

#define SL_WARN_LIMIT(LOG, INTERVAL, FMT, ...) \
  SL_LOG_LIMIT((LOG), soralog::Level::WARN, INTERVAL, (FMT), ##__VA_ARGS__)
#define SL_WARN_EVERY_N(LOG, N, FMT, ...) \
  SL_LOG_EVERY_N((LOG), soralog::Level::WARN, N, (FMT), ##__VA_ARGS__)
#define SL_WARN_ONCE(LOG, FMT, ...) \
  SL_LOG_ONCE((LOG), soralog::Level::WARN, (FMT), ##__VA_ARGS__)

#define SL_ERROR_LIMIT(LOG, INTERVAL, FMT, ...) \
  SL_LOG_LIMIT(                                 \
      (LOG), soralog::detail::level_error, INTERVAL, (FMT), ##__VA_ARGS__)
#define SL_ERROR_EVERY_N(LOG, N, FMT, ...) \
  SL_LOG_EVERY_N((LOG), soralog::detail::level_error, N, (FMT), ##__VA_ARGS__)
#define SL_ERROR_ONCE(LOG, FMT, ...) \
  SL_LOG_ONCE((LOG), soralog::detail::level_error, (FMT), ##__VA_ARGS__)

#define SL_CRITICAL_LIMIT(LOG, INTERVAL, FMT, ...) \
  SL_LOG_LIMIT((LOG), soralog::Level::CRITICAL, INTERVAL, (FMT), ##__VA_ARGS__)
#define SL_CRITICAL_EVERY_N(LOG, N, FMT, ...) \
  SL_LOG_EVERY_N((LOG), soralog::Level::CRITICAL, N, (FMT), ##__VA_ARGS__)
#define SL_CRITICAL_ONCE(LOG, FMT, ...) \
  SL_LOG_ONCE((LOG), soralog::Level::CRITICAL, (FMT), ##__VA_ARGS__)

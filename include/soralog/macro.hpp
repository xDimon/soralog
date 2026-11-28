/**
 * Copyright Soramitsu Co., 2021-2023
 * Copyright Quadrivium Co., 2023
 * All Rights Reserved
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <soralog/logger.hpp>

#include <type_traits>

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
 * @brief Whether a format is checked: a string literal, as its type and its
 * spelling tell. As a value of std::true_type or std::false_type, the first
 * argument of the call that logs: the call takes a literal format as
 * `fmt::format_string` of its arguments, and fmt checks it when the code
 * compiles. Nothing is evaluated for the check: the arguments are evaluated
 * once, by the call itself.
 *
 * With `SORALOG_NO_FORMAT_CHECK` nothing is checked.
 */
#ifndef SORALOG_NO_FORMAT_CHECK
#define _SL_IS_FORMAT_LITERAL(FMT)                         \
  (soralog::detail::is_const_char_array_v<decltype((FMT))> \
   and soralog::detail::is_string_literal_spelling(#FMT))
#define _SL_FORMAT_KIND(FMT) \
  std::bool_constant<_SL_IS_FORMAT_LITERAL(FMT)> {}
#else
#define _SL_IS_FORMAT_LITERAL(FMT) false
#define _SL_FORMAT_KIND(FMT) \
  std::false_type {}
#endif

namespace soralog::detail {

  /**
   * @brief Logs a literal format of a plain logging macro: given twice, as
   * `fmt::format_string`, which checks it, and as the array, which goes on
   * as it is, its length known at compile time. A literal is evaluated twice
   * at no cost; a view of the checked format would cost the call a copy.
   */
  template <typename Log, size_t N, typename... Args>
  void log_literal(std::true_type,
                   Log &&log,
                   Level level,
                   fmt::format_string<const Args &...>,
                   const char (&format)[N],  // NOLINT(*-avoid-c-arrays)
                   const Args &...args) {
    log->log(level, format, args...);
  }

  /// Not a literal: never called, the branch of the macro with it is
  /// discarded; it only has to compile
  template <typename Log, typename... Any>
  void log_literal(std::false_type, Log &&, Level, const Any &...) {}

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
#define _SL_LOG_IF_LEVEL(LOG, LVL, FMT, ...)                   \
  do {                                                         \
    auto &&_sl_log_log = (LOG);                                \
    soralog::Level _sl_log_level = (LVL);                      \
    if (_sl_log_log->level() >= _sl_log_level) {               \
      if constexpr (_SL_IS_FORMAT_LITERAL(FMT)) {              \
        soralog::detail::log_literal(_SL_FORMAT_KIND(FMT),     \
                                     _sl_log_log,              \
                                     _sl_log_level,            \
                                     (FMT),                    \
                                     (FMT),                    \
                                     ##__VA_ARGS__);           \
      } else {                                                 \
        _sl_log_log->log(_sl_log_level, (FMT), ##__VA_ARGS__); \
      }                                                        \
    }                                                          \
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

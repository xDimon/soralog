/**
 * Copyright Quadrivium LLC
 * All Rights Reserved
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <cstdlib>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include <soralog/level.hpp>
#include <soralog/logger.hpp>

namespace soralog {

  /**
   * @brief Returns a logger that needs no setup: one call, and it writes.
   *
   * The logger writes to the console - "stdout" or "stderr" - or to a file,
   * any other target being its path, in UTF-8. Lines carry the place of a
   * call made by a macro; the console gets colors where they are seen
   * (`color: auto`). The first call for a target creates its sink.
   *
   * The loggers live in a logging system of their own, separate from any
   * LoggingSystem of the application, created on the first call and never
   * destroyed: lines logged from destructors of static objects still find
   * it. Its sinks are flushed at exit (std::atexit); a line logged after
   * that, by a destructor of a static object created before the first call
   * or by a thread still running, may be lost. The flush is registered by
   * this inline function, in the module that calls it: on Windows a handler
   * registered by a DLL runs when the DLL is unloaded, after the threads of
   * the sinks are gone, so call it from the executable there.
   *
   * @param name Name of the logger. A logger of this name that is still in
   * use is returned as it is, with the level and target it got first.
   * @param level Level of the logger.
   * @param target "stdout", "stderr" or the path of a file.
   * @return The logger. Thread-safe.
   */
  namespace detail {
    /// The logger of simpleLogger(), without the registration of the flush
    std::shared_ptr<Logger> makeSimpleLogger(std::string name,
                                             Level level,
                                             std::string_view target);

    /// Flushes the sinks of the loggers of simpleLogger()
    void flushSimpleLoggers() noexcept;
  }  // namespace detail

  inline std::shared_ptr<Logger> simpleLogger(
      std::string name = "main",
      Level level = Level::INFO,
      std::string_view target = "stdout") {
    [[maybe_unused]] static const bool kFlushedAtExit =
        std::atexit(&detail::flushSimpleLoggers) == 0;
    return detail::makeSimpleLogger(std::move(name), level, target);
  }

}  // namespace soralog

/**
 * Copyright Quadrivium LLC
 * All Rights Reserved
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @brief Example: macros beyond plain logging.
 *
 * SL_ASSERT checks a condition in every build and logs it when it is false,
 * at the level given; at FATAL it aborts the process after the line.
 * SL_<LEVEL>_LIMIT, _EVERY_N and _ONCE keep a few lines of a call site that
 * repeats and count the rest.
 */

#include <chrono>
#include <thread>
#include <type_traits>
#include <vector>

#include <soralog/impl/sink_to_console.hpp>
#include <soralog/logging_system.hpp>
#include <soralog/macro.hpp>

int main() {
  // Console output with colors, everything from the TRACE level up
  soralog::LoggingSystem log_system;
  log_system.makeSink<soralog::SinkToConsole>(
      "console",
      soralog::Level::TRACE,
      soralog::SinkToConsole::Stream::STDOUT,
      true);
  log_system.makeGroup("main", {}, "console", soralog::Level::TRACE);
  auto logger = log_system.getLogger("Macros", "main");

  std::vector<int> queue{1, 2, 3};

  // A condition that holds: nothing is logged, the message is not formatted
  SL_ASSERT(logger, ERROR, not queue.empty(), "queue is empty");

  // A false condition without a message:
  // "Assertion failed: queue.size() > 3 (main.cpp:<line>)" at the WARN level
  SL_ASSERT(logger, WARN, queue.size() > 3);

  // With a message, formatted only when the condition is false; a literal
  // format is checked against its arguments at compile time
  SL_ASSERT(logger, ERROR, queue.front() == 0, "front is {}", queue.front());

  // A condition with a comma outside parentheses goes in parentheses
  SL_ASSERT(logger, INFO, (std::is_same_v<decltype(queue)::value_type, int>));

  // At FATAL the process is aborted after the line, even if the logger is
  // turned off:
  //   SL_ASSERT(logger, FATAL, queue.size() == 3, "queue is corrupt");

  using namespace std::chrono_literals;

  // A storm of the same line: at most one a second; the next one says how
  // many were suppressed. Here: "retry 0", then "retry 300 (+299 suppressed)"
  for (int i = 0; i <= 300; ++i) {
    SL_WARN_LIMIT(logger, 1s, "retry {}", i);
    if (i == 299) {
      std::this_thread::sleep_for(1100ms);
    }
  }

  // Every 100th call: "batch 1", "batch 101", "batch 201"
  for (int i = 1; i <= 250; ++i) {
    SL_DEBUG_EVERY_N(logger, 100, "batch {}", i);
  }

  // The first call only
  for (int i = 0; i < 3; ++i) {
    SL_INFO_ONCE(logger, "configuration is not found, using defaults");
  }
}

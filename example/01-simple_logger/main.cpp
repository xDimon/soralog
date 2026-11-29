/**
 * Copyright Quadrivium LLC
 * All Rights Reserved
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @brief Example: a logger in one call.
 *
 * simpleLogger() needs no configuration: it writes to the console or to a
 * file, with the place of the call and, in a terminal, with colors.
 */

#include <soralog/macro.hpp>
#include <soralog/simple_logger.hpp>

int main() {
  // Named "main", from the INFO level up, to stdout
  auto logger = soralog::simpleLogger();
  SL_INFO(logger, "Hello, {}!", "world");

  // Another one, from the DEBUG level up, to stderr; a target other than
  // "stdout" and "stderr" is the path of a file
  auto debug = soralog::simpleLogger("debug", soralog::Level::DEBUG, "stderr");
  SL_DEBUG(debug, "The answer is {}", 42);
}

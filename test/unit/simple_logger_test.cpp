/**
 * Copyright Quadrivium LLC
 * All Rights Reserved
 * SPDX-License-Identifier: Apache-2.0
 */

#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <random>
#include <regex>
#include <sstream>
#include <string>

#include <soralog/macro.hpp>
#include <soralog/simple_logger.hpp>

using namespace soralog;

namespace {
  /// A path in the temporary directory, unique to the test run
  std::string tempPath(const std::string &name) {
    static const auto run = std::to_string(std::random_device{}());
    auto path = std::filesystem::temp_directory_path()
              / ("soralog_simple_logger_test_" + run + "_" + name + ".log");
    std::filesystem::remove(path);
    auto utf8 = path.u8string();
    return {utf8.begin(), utf8.end()};
  }

  std::string read(const std::string &path) {
    std::ifstream file(
        std::filesystem::path(std::u8string(path.begin(), path.end())));
    return {std::istreambuf_iterator<char>(file),
            std::istreambuf_iterator<char>()};
  }
}  // namespace

/**
 * @test File
 * @brief Tests a simple logger writing to a file.
 *
 * @given A simple logger of a file, at the INFO level.
 * @when A line is logged at INFO by a macro and one at DEBUG; the logger is
 *       flushed.
 * @then The file has the INFO line with the place of the call, not the
 *       DEBUG one.
 */
TEST(SimpleLoggerTest, File) {
  auto path = tempPath("file");
  auto logger = simpleLogger("file_test", Level::INFO, path);
  SL_INFO(logger, "written {}", 1);
  SL_DEBUG(logger, "not written {}", 2);
  logger->flush();

  auto text = read(path);
  EXPECT_NE(text.find("  file_test  simple_logger_test.cpp:"),
            std::string::npos)
      << text;
  EXPECT_NE(text.find("  written 1\n"), std::string::npos) << text;
  EXPECT_EQ(text.find("not written"), std::string::npos) << text;
  std::filesystem::remove(path);
}

/**
 * @test SameName
 * @brief Tests that a name gives the same logger while it is in use.
 *
 * @given A simple logger.
 * @when simpleLogger() is called again with its name, another level and
 *       another target.
 * @then The same logger is returned, with its first level.
 */
TEST(SimpleLoggerTest, SameName) {
  auto first = simpleLogger("same_test", Level::WARN, tempPath("same"));
  auto second = simpleLogger("same_test", Level::TRACE, "stdout");
  EXPECT_EQ(first, second);
  EXPECT_EQ(second->level(), Level::WARN);
}

/**
 * @test Console
 * @brief Tests a simple logger writing to stdout.
 *
 * @given A simple logger of stdout; std::cout writes into a string.
 * @when A line is logged and the logger is flushed.
 * @then The line is in the string, with the place of the call.
 */
TEST(SimpleLoggerTest, Console) {
  auto logger = simpleLogger("console_test");
  std::stringstream out;
  auto *const stdout_buffer = std::cout.rdbuf(out.rdbuf());
  SL_WARN(logger, "to the {}", "console");
  logger->flush();
  std::cout.rdbuf(stdout_buffer);

  // Colors, if stdout of the test is a terminal, go out of the way
  auto text = std::regex_replace(out.str(), std::regex("\x1b\\[[0-9;]*m"), "");
  EXPECT_NE(text.find("  console_test  simple_logger_test.cpp:"),
            std::string::npos)
      << text;
  EXPECT_NE(text.find("  to the console\n"), std::string::npos) << text;
}

/**
 * @test FlushedAtExit
 * @brief Tests that the lines of a simple logger are written at exit.
 *
 * @given A simple logger of a file, which writes with a delay of a second.
 * @when A process logs a line and exits at once.
 * @then The file has the line.
 */
TEST(SimpleLoggerTest, FlushedAtExit) {
  // The child runs this test anew: the sinks of the other tests have threads
  // here already, and a thread sanitizer allows none to start after a fork
  // of a process with threads
  GTEST_FLAG_SET(death_test_style, "threadsafe");
  // The same path in the child, which computes it again: not a random one
  auto utf8 = (std::filesystem::temp_directory_path()
               / "soralog_simple_logger_test_exit.log")
                  .u8string();
  const std::string path(utf8.begin(), utf8.end());
  std::filesystem::remove(path);
  EXPECT_EXIT(
      {
        auto logger = simpleLogger("exit_test", Level::INFO, path);
        SL_INFO(logger, "logged before exit");
        std::exit(0);
      },
      ::testing::ExitedWithCode(0),
      "");
  auto text = read(path);
  EXPECT_NE(text.find("logged before exit"), std::string::npos) << text;
  std::filesystem::remove(path);
}

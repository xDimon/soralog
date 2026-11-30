/**
 * Copyright Quadrivium LLC
 * All Rights Reserved
 * SPDX-License-Identifier: Apache-2.0
 */

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include <soralog/impl/sink_to_file.hpp>
#include <soralog/logging_system.hpp>
#include <soralog/macro.hpp>

using namespace soralog;

/**
 * @test FatalReachesFile
 * @brief Tests that a failed FATAL assertion is in the file before the abort.
 *
 * @given A logging system with a file sink that writes with a delay.
 * @when SL_ASSERT checks a false condition at the FATAL level.
 * @then The process aborts, and the file has the line of the failure.
 */
TEST(AssertTest, FatalReachesFile) {
  // Not the pid: on Windows the child of a death test runs the test anew and
  // has its own pid, while the path has to be the same
  auto path =
      std::filesystem::temp_directory_path() / "soralog_assert_test_fatal.log";
  std::filesystem::remove(path);

  EXPECT_DEATH(
      {
        LoggingSystem system;
        system.makeSink<SinkToFile>("file",
                                    Level::TRACE,
                                    path,
                                    Sink::ThreadInfoType::NONE,
                                    64,     // Capacity, events
                                    256,    // Max message length, bytes
                                    16384,  // Buffer size, bytes
                                    1000);  // Latency, ms: only the abort
                                            // gets the line written
        system.makeGroup("main", {}, "file", Level::TRACE);
        auto logger = system.getLogger("test", "main");
        SL_ASSERT(logger, FATAL, 1 + 1 == 3, "arithmetic is {}", "broken");
      },
      "");

  std::stringstream content;
  {
    std::ifstream file(path);
    content << file.rdbuf();
  }  // Closed first: Windows does not remove a file open in a process
  std::filesystem::remove(path);
  auto text = content.str();
  auto begin = text.find("Assertion failed: 1 + 1 == 3 (assert_test.cpp:");
  ASSERT_NE(begin, std::string::npos) << text;
  EXPECT_NE(text.find("): arithmetic is broken", begin), std::string::npos)
      << text;
}

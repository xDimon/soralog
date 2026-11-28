/**
 * Copyright Quadrivium LLC
 * All Rights Reserved
 * SPDX-License-Identifier: Apache-2.0
 */

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <random>
#include <sstream>
#include <string>

#include <soralog/impl/configurator_from_yaml.hpp>
#include <soralog/impl/sink_to_console.hpp>
#include <soralog/impl/sink_to_file.hpp>
#include <soralog/logging_system.hpp>
#include <soralog/macro.hpp>

using namespace soralog;

/**
 * @class SourceLocationTest
 * @brief Writing of the place of a logging call by sinks.
 *
 * Each test logs into files of its own temporary directory and reads them.
 */
class SourceLocationTest : public ::testing::Test {
 protected:
  void SetUp() override {
    std::random_device random;
    dir_ = std::filesystem::temp_directory_path()
         / ("soralog_source_location_test_" + std::to_string(random()));
    ASSERT_TRUE(std::filesystem::create_directory(dir_));
  }

  void TearDown() override {
    std::error_code ec;
    std::filesystem::remove_all(dir_, ec);
  }

  /// A file sink writing at once, with or without the place of the call
  std::shared_ptr<SinkToFile> fileSink(const std::string &name,
                                       bool with_source_location) {
    return std::make_shared<SinkToFile>(name,
                                        Level::TRACE,
                                        dir_ / (name + ".log"),
                                        Sink::ThreadInfoType::NONE,
                                        16,     // Capacity, events
                                        128,    // Max message length, bytes
                                        16384,  // Buffer size, bytes
                                        0,      // Latency: write at once
                                        Sink::AtFaultReactionType::WAIT,
                                        with_source_location);
  }

  std::string read(const std::string &name) {
    std::ifstream file(dir_ / (name + ".log"));
    return {std::istreambuf_iterator<char>(file),
            std::istreambuf_iterator<char>()};
  }

  std::filesystem::path dir_;
};

/**
 * @test FileSink
 * @brief Tests the place of the call in the lines of a file sink.
 *
 * @given A file sink that writes the place of the call and one that does not.
 * @when An event with a place and one without it are pushed into each.
 * @then The first sink writes "file:line" between the logger name and the
 *       message for the event with a place, and nothing for the other; the
 *       second sink writes the lines as before.
 */
TEST_F(SourceLocationTest, FileSink) {
  static constexpr SourceLocation location{"caller.cpp", 42};
  for (auto [name, with_source_location] :
       {std::pair{"with", true}, std::pair{"without", false}}) {
    auto sink = fileSink(name, with_source_location);
    sink->push(&location, "logger", Level::INFO, "located {}", 1);
    sink->push("logger", Level::INFO, "unlocated {}", 2);
    sink->flush();
  }

  auto with = read("with");
  EXPECT_NE(with.find("  logger  caller.cpp:42  located 1\n"),
            std::string::npos)
      << with;
  EXPECT_NE(with.find("  logger  unlocated 2\n"), std::string::npos) << with;

  auto without = read("without");
  EXPECT_NE(without.find("  logger  located 1\n"), std::string::npos)
      << without;
  EXPECT_EQ(without.find("caller.cpp"), std::string::npos) << without;
}

/**
 * @test TemporaryLocation
 * @brief Tests that an event does not depend on the place object given.
 *
 * @given A file sink that writes the place of the call, with a delay.
 * @when An event is pushed with a place in a temporary object, which is gone
 *       and its memory reused before the sink writes.
 * @then The line has the place as it was given.
 */
TEST_F(SourceLocationTest, TemporaryLocation) {
  auto sink = std::make_shared<SinkToFile>("temporary",
                                           Level::TRACE,
                                           dir_ / "temporary.log",
                                           Sink::ThreadInfoType::NONE,
                                           16,
                                           128,
                                           16384,
                                           1000,  // Latency: write later
                                           Sink::AtFaultReactionType::WAIT,
                                           true);
  {
    SourceLocation location{"temporary.cpp", 11};
    sink->push(&location, "logger", Level::INFO, "message");
    location = {"overwritten.cpp", 99};
  }
  sink->flush();

  auto text = read("temporary");
  EXPECT_NE(text.find("  logger  temporary.cpp:11  message\n"),
            std::string::npos)
      << text;
}

/**
 * @test LongFileName
 * @brief Tests that a long file name is cut.
 *
 * @given A file sink that writes the place of the call.
 * @when An event of a file with a name of 40 characters is pushed.
 * @then The first 32 characters of the name are written, then the line.
 */
TEST_F(SourceLocationTest, LongFileName) {
  static constexpr SourceLocation location{
      "a_file_with_a_rather_long_name_0123.cpp", 7};
  auto sink = fileSink("long", true);
  sink->push(&location, "logger", Level::INFO, "message");
  sink->flush();

  auto text = read("long");
  EXPECT_NE(
      text.find("  logger  a_file_with_a_rather_long_name_0:7  message\n"),
      std::string::npos)
      << text;
}

/**
 * @test ConsoleSink
 * @brief Tests the place of the call in the lines of a console sink.
 *
 * @given A console sink that writes the place of the call, without colors.
 * @when An event with a place is pushed.
 * @then "file:line" is written between the logger name and the message.
 */
TEST_F(SourceLocationTest, ConsoleSink) {
  static constexpr SourceLocation location{"caller.cpp", 43};
  std::stringstream out;
  auto *const stdout_buffer = std::cout.rdbuf(out.rdbuf());
  {
    auto sink = std::make_shared<SinkToConsole>("console",
                                                Level::TRACE,
                                                SinkToConsole::Stream::STDOUT,
                                                false,
                                                Sink::ThreadInfoType::NONE,
                                                16,
                                                128,
                                                16384,
                                                0,
                                                Sink::AtFaultReactionType::WAIT,
                                                true);
    sink->push(&location, "logger", Level::INFO, "located");
    sink->flush();
  }
  std::cout.rdbuf(stdout_buffer);

  EXPECT_NE(out.str().find("  logger  caller.cpp:43  located\n"),
            std::string::npos)
      << out.str();
}

/**
 * @test MacrosAndMethods
 * @brief Tests that the macros give the place of the call and the methods
 *        do not.
 *
 * @given A logging system configured by YAML with a file sink that writes
 *        the place of the call.
 * @when A line is logged by a macro and a line by a method of the logger.
 * @then The line of the macro has the name of this file and the line of the
 *       call; the line of the method has no place.
 */
TEST_F(SourceLocationTest, MacrosAndMethods) {
  auto path = dir_ / "yaml.log";
  auto path_str = path.u8string();
  auto yaml = "sinks:\n"
              "  - name: file\n"
              "    type: file\n"
              "    path: '"
            + std::string(path_str.begin(), path_str.end())
            + "'\n"
              "    latency: 0\n"
              "    source_location: true\n"
              "groups:\n"
              "  - name: main\n"
              "    sink: file\n"
              "    level: trace\n";
  int line = 0;
  {
    LoggingSystem system(std::make_shared<ConfiguratorFromYAML>(yaml));
    auto result = system.configure();
    ASSERT_FALSE(result.has_error) << result.message;
    EXPECT_FALSE(result.has_warning) << result.message;

    auto logger = system.getLogger("test", "main");
    SL_INFO(logger, "by macro {}", 1);
    line = __LINE__ - 1;
    logger->info("by method {}", 2);
    logger->flush();
  }

  auto text = read("yaml");
  EXPECT_NE(text.find(fmt::format(
                "  test  source_location_test.cpp:{}  by macro 1\n", line)),
            std::string::npos)
      << text;
  EXPECT_NE(text.find("  test  by method 2\n"), std::string::npos) << text;
}

/**
 * @test InvalidValue
 * @brief Tests a wrong value of the property 'source_location'.
 *
 * @given A YAML configuration with 'source_location: everything' for a
 *        sink.
 * @when The logging system is configured.
 * @then A warning names the property and the sink, which writes no place.
 */
TEST_F(SourceLocationTest, InvalidValue) {
  std::string yaml =
      "sinks:\n"
      "  - name: console\n"
      "    type: console\n"
      "    source_location: everything\n"
      "groups:\n"
      "  - name: main\n"
      "    sink: console\n"
      "    level: info\n";
  LoggingSystem system(std::make_shared<ConfiguratorFromYAML>(yaml));
  auto result = system.configure();
  EXPECT_FALSE(result.has_error) << result.message;
  EXPECT_TRUE(result.has_warning);
  EXPECT_NE(result.message.find("Property 'source_location' of sink "
                                "'console' is not true or false"),
            std::string::npos)
      << result.message;
}

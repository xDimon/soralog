/**
 * Copyright Soramitsu Co., 2021-2023
 * Copyright Quadrivium Co., 2023
 * All Rights Reserved
 * SPDX-License-Identifier: Apache-2.0
 */

#include <gtest/gtest.h>

#include <fmt/format.h>
#if defined(__cpp_impl_coroutine)
#include <coroutine>
#endif

#include <soralog/macro.hpp>

using namespace soralog;
using namespace testing;

/**
 * @class MacrosTest
 * @brief Test fixture for testing logging macros.
 *
 * This fixture provides a fake logger implementation and verifies that
 * different logging macros work as expected.
 */
class MacrosTest : public ::testing::Test {
 public:
  /**
   * @class FakeLogger
   * @brief A simple in-memory logger for testing logging macros.
   *
   * This logger stores the last log message and its level, allowing
   * tests to verify expected behavior.
   */
  struct FakeLogger {
    template <typename Format, typename... Args>
    void log(Level lvl, const Format &format, Args &&...args) {
      last_level = lvl;
      using OutputIt = decltype(message_buf.begin());
      size_t len =
          ::fmt::vformat_to_n<OutputIt>(
              message_buf.begin(),
              message_buf.size(),
              detail::compile_string_to_view(format),
              ::fmt::make_format_args(args...))
              .size;
      last_message = std::string_view(message_buf.data(),
                                      std::min(len, message_buf.size()));
    }

    /**
     * @brief Returns the current log level.
     * @return Level The logging level (default: TRACE).
     */
    static Level level() {
      return Level::TRACE;
    }

    Level last_level = Level::OFF;      ///< Stores the last logged level
    std::array<char, 100> message_buf;  ///< Buffer for storing last message
    std::string_view last_message;      ///< Stores the last logged message
  };

  void SetUp() override {
    logger_ = std::make_shared<FakeLogger>();
  }
  void TearDown() override {}

  std::shared_ptr<FakeLogger> logger_;

  std::shared_ptr<FakeLogger> logger() const {
    return logger_;
  }
};

/**
 * @test NoArg
 * @brief Tests logging macros without arguments.
 *
 * @given A logger instance.
 * @when Logging macros are called without additional arguments.
 * @then The correct log level and message should be recorded.
 */
TEST_F(MacrosTest, NoArg) {
  SL_TRACE(logger(), "Trace: no arg");
  EXPECT_TRUE(logger_->last_level == Level::TRACE);
  EXPECT_TRUE(logger_->last_message == "Trace: no arg");

  SL_DEBUG(logger(), "Debug: no arg");
  EXPECT_TRUE(logger_->last_level == Level::DEBUG);
  EXPECT_TRUE(logger_->last_message == "Debug: no arg");

  SL_VERBOSE(logger(), "Verbose: no arg");
  EXPECT_TRUE(logger_->last_level == Level::VERBOSE);
  EXPECT_TRUE(logger_->last_message == "Verbose: no arg");

  SL_INFO(logger(), "Info: no arg");
  EXPECT_TRUE(logger_->last_level == Level::INFO);
  EXPECT_TRUE(logger_->last_message == "Info: no arg");

  SL_WARN(logger(), "Warning: no arg");
  EXPECT_TRUE(logger_->last_level == Level::WARN);
  EXPECT_TRUE(logger_->last_message == "Warning: no arg");

  SL_ERROR(logger(), "Error: no arg");
  EXPECT_TRUE(logger_->last_level == Level::ERROR);
  EXPECT_TRUE(logger_->last_message == "Error: no arg");

  SL_CRITICAL(logger(), "Critical: no arg");
  EXPECT_TRUE(logger_->last_level == Level::CRITICAL);
  EXPECT_TRUE(logger_->last_message == "Critical: no arg");
}

/**
 * @test OneArg
 * @brief Tests logging macros with one argument.
 *
 * @given A logger instance.
 * @when Logging macros are called with a single argument.
 * @then The correct log level and formatted message should be recorded.
 */
TEST_F(MacrosTest, OneArg) {
  SL_TRACE(logger(), "Trace: one arg: {}", "string");
  EXPECT_TRUE(logger_->last_level == Level::TRACE);
  EXPECT_TRUE(logger_->last_message == "Trace: one arg: string");

  SL_DEBUG(logger(), "Debug: one arg: {}", "string");
  EXPECT_TRUE(logger_->last_level == Level::DEBUG);
  EXPECT_TRUE(logger_->last_message == "Debug: one arg: string");

  SL_VERBOSE(logger(), "Verbose: one arg: {}", "string");
  EXPECT_TRUE(logger_->last_level == Level::VERBOSE);
  EXPECT_TRUE(logger_->last_message == "Verbose: one arg: string");

  SL_INFO(logger(), "Info: one arg: {}", "string");
  EXPECT_TRUE(logger_->last_level == Level::INFO);
  EXPECT_TRUE(logger_->last_message == "Info: one arg: string");

  SL_WARN(logger(), "Warning: one arg: {}", "string");
  EXPECT_TRUE(logger_->last_level == Level::WARN);
  EXPECT_TRUE(logger_->last_message == "Warning: one arg: string");

  SL_ERROR(logger(), "Error: one arg: {}", "string");
  EXPECT_TRUE(logger_->last_level == Level::ERROR);
  EXPECT_TRUE(logger_->last_message == "Error: one arg: string");

  SL_CRITICAL(logger(), "Critical: one arg: {}", "string");
  EXPECT_TRUE(logger_->last_level == Level::CRITICAL);
  EXPECT_TRUE(logger_->last_message == "Critical: one arg: string");
}

/**
 * @test TwoArg
 * @brief Tests logging macros with two arguments.
 *
 * @given A logger instance.
 * @when Logging macros are called with two arguments.
 * @then The correct log level and formatted message should be recorded.
 */
TEST_F(MacrosTest, TwoArg) {
  SL_TRACE(logger(), "Trace: two args: {} and {}", 1, 2.3);
  EXPECT_TRUE(logger_->last_level == Level::TRACE);
  EXPECT_TRUE(logger_->last_message == "Trace: two args: 1 and 2.3");

  SL_DEBUG(logger(), "Debug: two args: {} and {}", 1, 2.3);
  EXPECT_TRUE(logger_->last_level == Level::DEBUG);
  EXPECT_TRUE(logger_->last_message == "Debug: two args: 1 and 2.3");

  SL_VERBOSE(logger(), "Verbose: two args: {} and {}", 1, 2.3);
  EXPECT_TRUE(logger_->last_level == Level::VERBOSE);
  EXPECT_TRUE(logger_->last_message == "Verbose: two args: 1 and 2.3");

  SL_INFO(logger(), "Info: two args: {} and {}", 1, 2.3);
  EXPECT_TRUE(logger_->last_level == Level::INFO);
  EXPECT_TRUE(logger_->last_message == "Info: two args: 1 and 2.3");

  SL_WARN(logger(), "Warning: two args: {} and {}", 1, 2.3);
  EXPECT_TRUE(logger_->last_level == Level::WARN);
  EXPECT_TRUE(logger_->last_message == "Warning: two args: 1 and 2.3");

  SL_ERROR(logger(), "Error: two args: {} and {}", 1, 2.3);
  EXPECT_TRUE(logger_->last_level == Level::ERROR);
  EXPECT_TRUE(logger_->last_message == "Error: two args: 1 and 2.3");

  SL_CRITICAL(logger(), "Critical: two args: {} and {}", 1, 2.3);
  EXPECT_TRUE(logger_->last_level == Level::CRITICAL);
  EXPECT_TRUE(logger_->last_message == "Critical: two args: 1 and 2.3");
}

/**
 * @test TwentyArg
 * @brief Tests logging macros with twenty arguments.
 *
 * @given A logger instance.
 * @when Logging macros are called with exactly twenty arguments.
 * @then The correct log level and formatted message should be recorded.
 */
TEST_F(MacrosTest, TwentyArg) {
  // clang-format off
  SL_TRACE(logger(), "Trace: twenty args: {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}",
           1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20);
  EXPECT_TRUE(logger_->last_level == Level::TRACE);
  EXPECT_TRUE(logger_->last_message == "Trace: twenty args: 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20");

  SL_DEBUG(logger(), "Debug: twenty args: {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}",
           1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20);
  EXPECT_TRUE(logger_->last_level == Level::DEBUG);
  EXPECT_TRUE(logger_->last_message == "Debug: twenty args: 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20");

  SL_VERBOSE(logger(), "Verbose: twenty args: {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}",
             1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20);
  EXPECT_TRUE(logger_->last_level == Level::VERBOSE);
  EXPECT_TRUE(logger_->last_message == "Verbose: twenty args: 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20");

  SL_INFO(logger(), "Info: twenty args: {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}",
          1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20);
  EXPECT_TRUE(logger_->last_level == Level::INFO);
  EXPECT_TRUE(logger_->last_message == "Info: twenty args: 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20");

  SL_WARN(logger(),"Warning: twenty args: {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}",
          1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20);
  EXPECT_TRUE(logger_->last_level == Level::WARN);
  EXPECT_TRUE(logger_->last_message == "Warning: twenty args: 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20");

  SL_ERROR(logger(), "Error: twenty args: {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}",
           1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20);
  EXPECT_TRUE(logger_->last_level == Level::ERROR);
  EXPECT_TRUE(logger_->last_message == "Error: twenty args: 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20");

  SL_CRITICAL(logger(), "Critical: twenty args: {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}",
              1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20);
  EXPECT_TRUE(logger_->last_level == Level::CRITICAL);
  EXPECT_TRUE(logger_->last_message == "Critical: twenty args: 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20");
  // clang-format on
}
/**
 * @test CustomLevel
 * @brief Tests logging macros with dynamically computed log levels.
 *
 * @given A logger instance.
 * @when Logging macros are called with computed log levels.
 * @then The correct level and formatted message should be recorded.
 */
TEST_F(MacrosTest, CustomLevel) {
  auto calculatedLevel = [](Level level) { return level; };

  SL_LOG(logger(), Level::TRACE, "Custom: trace");
  EXPECT_TRUE(logger_->last_level == Level::TRACE);
  EXPECT_TRUE(logger_->last_message == "Custom: trace");

  SL_LOG(logger(), Level::DEBUG, "Custom: {}", "debug");
  EXPECT_TRUE(logger_->last_level == Level::DEBUG);
  EXPECT_TRUE(logger_->last_message == "Custom: debug");

  SL_LOG(logger(), Level::VERBOSE, "Custom: {} is {}", "level", "verbose");
  EXPECT_TRUE(logger_->last_level == Level::VERBOSE);
  EXPECT_TRUE(logger_->last_message == "Custom: level is verbose");

  SL_LOG(logger(), calculatedLevel(Level::INFO), "Custom: {}", "info");
  EXPECT_TRUE(logger_->last_level == Level::INFO);
  EXPECT_TRUE(logger_->last_message == "Custom: info");

  SL_LOG(logger(), calculatedLevel(Level::WARN), "Custom: {}", "warning");
  EXPECT_TRUE(logger_->last_level == Level::WARN);
  EXPECT_TRUE(logger_->last_message == "Custom: warning");

  SL_LOG(logger(), calculatedLevel(Level::ERROR), "Custom: {}", "error");
  EXPECT_TRUE(logger_->last_level == Level::ERROR);
  EXPECT_TRUE(logger_->last_message == "Custom: error");

  // clang-format off
  SL_LOG(logger(), calculatedLevel(Level::CRITICAL),
         "Custom: critical; {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}",
         1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20);
  EXPECT_TRUE(logger_->last_level == Level::CRITICAL);
  EXPECT_TRUE(logger_->last_message == "Custom: critical; 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20");
  // clang-format on
}

/**
 * @test CalculatedFormat
 * @brief Tests logging macros with dynamically calculated format strings.
 *
 * @given A logger instance.
 * @when Different types of format strings (string literals, C-strings,
 *        std::string_view, std::string) are used in logging macros.
 * @then The formatted log message should match the expected output.
 */
/**
 * @test FatalIsOneStatement
 * @brief Tests that SL_FATAL expands to one statement, like the other macros.
 *
 * @given A logger instance.
 * @when SL_FATAL is the body of an if branch followed by else.
 * @then The code compiles, and the macro logs at the FATAL level.
 */
TEST_F(MacrosTest, FatalIsOneStatement) {
  bool other_branch = false;
  // clang-format off: braces would hide a stray semicolon after the macro
  if (logger_->last_level == Level::OFF)
    SL_FATAL(logger(), "Fatal: {}", "one statement");
  else
    other_branch = true;
  // clang-format on
  EXPECT_FALSE(other_branch);
  EXPECT_TRUE(logger_->last_level == Level::FATAL);
  EXPECT_TRUE(logger_->last_message == "Fatal: one statement");
}

/**
 * @test CheckEvaluatesNothing
 * @brief Tests that the compile-time format check evaluates neither the
 * format nor the arguments.
 *
 * @given A logger instance, a format and arguments built by counting calls.
 * @when Messages are logged with a literal and with a built format.
 * @then The format and each argument are evaluated once per message.
 */
TEST_F(MacrosTest, CheckEvaluatesNothing) {
  int formats = 0;
  int args = 0;
  auto format = [&] {
    ++formats;
    return std::string("built: {}");
  };
  auto arg = [&] { return ++args; };

  SL_INFO(logger(), "literal: {}", arg());
  EXPECT_EQ(args, 1);
  EXPECT_TRUE(logger_->last_message == "literal: 1");

  SL_INFO(logger(), format(), arg());
  EXPECT_EQ(formats, 1);
  EXPECT_EQ(args, 2);
  EXPECT_TRUE(logger_->last_message == "built: 2");
}

/**
 * @test UncheckedFormats
 * @brief Tests that formats which are not literals compile unchecked.
 *
 * @given A logger instance and formats kept in arrays.
 * @when Messages are logged with them.
 * @then They compile and are formatted at run time, as before the check.
 */
TEST_F(MacrosTest, UncheckedFormats) {
  // A const array has the type of a literal, but is not checked
  static const char const_array[] = "const array: {}";
  SL_INFO(logger(), const_array, 1);
  EXPECT_TRUE(logger_->last_message == "const array: 1");

  // An array that may change at run time
  char buffer[] = "buffer: {}";
  SL_INFO(logger(), buffer, 2);
  EXPECT_TRUE(logger_->last_message == "buffer: 2");
}

/**
 * @test AssertPasses
 * @brief Tests that a true condition of SL_ASSERT logs nothing.
 *
 * @given A logger instance and a condition that holds.
 * @when SL_ASSERT checks it with a message.
 * @then Nothing is logged, the condition is evaluated once, the arguments of
 * the message are not evaluated.
 */
TEST_F(MacrosTest, AssertPasses) {
  int conditions = 0;
  int args = 0;
  auto condition = [&] { return ++conditions > 0; };
  auto arg = [&] { return ++args; };

  SL_ASSERT(logger(), ERROR, condition(), "arg: {}", arg());
  EXPECT_EQ(conditions, 1);
  EXPECT_EQ(args, 0);
  EXPECT_TRUE(logger_->last_level == Level::OFF);
}

/**
 * @test AssertFails
 * @brief Tests the line of a false condition of SL_ASSERT.
 *
 * @given A logger instance and a condition that does not hold.
 * @when SL_ASSERT checks it without a message and with one.
 * @then The condition, the file and the line are logged at the given level,
 * followed by the message if there is one.
 */
TEST_F(MacrosTest, AssertFails) {
  int value = 1;

  SL_ASSERT(logger(), ERROR, value > 1);
  int line = __LINE__ - 1;
  EXPECT_TRUE(logger_->last_level == Level::ERROR);
  EXPECT_EQ(
      logger_->last_message,
      fmt::format("Assertion failed: value > 1 (macros_test.cpp:{})", line));

  SL_ASSERT(logger(), WARN, value == 2, "value is {}", value);
  line = __LINE__ - 1;
  EXPECT_TRUE(logger_->last_level == Level::WARN);
  EXPECT_EQ(logger_->last_message,
            fmt::format("Assertion failed: value == 2 (macros_test.cpp:{}): "
                        "value is 1",
                        line));

  std::string format = "built {}";
  SL_ASSERT(logger(), CRITICAL, value == 3, format, "message");
  EXPECT_TRUE(logger_->last_level == Level::CRITICAL);
  EXPECT_TRUE(logger_->last_message.ends_with("): built message"));
}

/**
 * @test AssertBelowLevel
 * @brief Tests SL_ASSERT at a level the logger does not log.
 *
 * @given A logger at the WARN level and a condition that does not hold.
 * @when SL_ASSERT checks it at the DEBUG level.
 * @then The condition is evaluated, nothing is logged.
 */
TEST_F(MacrosTest, AssertBelowLevel) {
  struct WarnLogger : FakeLogger {
    static Level level() {
      return Level::WARN;
    }
  };
  auto logger = std::make_shared<WarnLogger>();
  int conditions = 0;

  SL_ASSERT(logger, DEBUG, ++conditions == 0, "never {}", "logged");
  EXPECT_EQ(conditions, 1);
  EXPECT_TRUE(logger->last_level == Level::OFF);
}

/**
 * @test AssertFatalAborts
 * @brief Tests that a false condition of SL_ASSERT at FATAL aborts.
 *
 * @given A logger instance that does not abort by itself.
 * @when SL_ASSERT checks a false condition at the FATAL level.
 * @then The process is aborted.
 */
TEST_F(MacrosTest, AssertFatalAborts) {
  EXPECT_DEATH(SL_ASSERT(logger(), FATAL, logger_ == nullptr), "");
}

/**
 * @test ArgumentOfMacro
 * @brief Tests that a logging macro can be an argument of another macro.
 *
 * @given A logger instance.
 * @when A logging macro with arguments is the statement of EXPECT_NO_THROW.
 * @then The code compiles: the expansion has no comma outside parentheses.
 */
TEST_F(MacrosTest, ArgumentOfMacro) {
  EXPECT_NO_THROW(SL_INFO(logger(), "In a macro: {} and {}", 1, 2));
  EXPECT_TRUE(logger_->last_message == "In a macro: 1 and 2");
}

namespace {
  /// Logs with arguments that depend on a template parameter
  template <typename Logger, typename T>
  void logDependent(const Logger &logger, T value) {
    SL_INFO(logger, "dependent {}", value);
    SL_ASSERT(logger, WARN, value < 0, "value {}", value);
  }

#if defined(__cpp_impl_coroutine)
  /// A coroutine that never suspends, enough for co_await in a statement
  struct Task {
    struct promise_type {
      Task get_return_object() {
        return {};
      }
      std::suspend_never initial_suspend() {
        return {};
      }
      std::suspend_never final_suspend() noexcept {
        return {};
      }
      void return_void() {}
      void unhandled_exception() {}
    };
  };

  /// Awaitable that is ready at once with a value
  struct Ready {
    int value;
    bool await_ready() const {
      return true;
    }
    void await_suspend(std::coroutine_handle<>) const {}
    int await_resume() const {
      return value;
    }
  };
#endif
}  // namespace

/**
 * @test InTemplates
 * @brief Tests the macros with arguments that depend on template parameters.
 *
 * @given A logger instance.
 * @when A function template and a generic lambda log their argument with a
 *       literal format, and SL_ASSERT checks it with a message.
 * @then The code compiles - the check of the format names no dependent
 *       template - and the lines are as for other code.
 */
TEST_F(MacrosTest, InTemplates) {
  logDependent(logger(), 7);
  EXPECT_TRUE(logger_->last_level == Level::WARN);
  EXPECT_TRUE(logger_->last_message.ends_with("): value 7"));

  auto generic = [this](auto value) {
    SL_DEBUG(logger(), "generic {}", value);
  };
  generic(2.5);
  EXPECT_TRUE(logger_->last_message == "generic 2.5");
}

/**
 * @test HandleWithArrow
 * @brief Tests the macros with a logger handle that has only operator->.
 *
 * @given A handle to a logger with operator-> and no operator*.
 * @when A line is logged through it.
 * @then The code compiles and the line is logged.
 */
TEST_F(MacrosTest, HandleWithArrow) {
  struct Handle {
    FakeLogger *logger;
    FakeLogger *operator->() const {
      return logger;
    }
  };
  Handle handle{logger_.get()};
  SL_INFO(handle, "through a handle: {}", 1);
  EXPECT_TRUE(logger_->last_message == "through a handle: 1");
}

#if defined(__cpp_impl_coroutine)
// GCC 10 needs -fcoroutines for coroutines; without them the test is left out
/**
 * @test CoAwaitInArguments
 * @brief Tests co_await in the arguments of the macros.
 *
 * @given A logger instance and a coroutine.
 * @when The coroutine logs a value it awaits, with a literal format.
 * @then The code compiles - the check of the format evaluates nothing - and
 *       the value is logged.
 */
TEST_F(MacrosTest, CoAwaitInArguments) {
  auto coroutine = [](std::shared_ptr<FakeLogger> logger) -> Task {
    SL_INFO(logger, "awaited {}", co_await Ready{5});
  };
  coroutine(logger_);
  EXPECT_TRUE(logger_->last_message == "awaited 5");
}
#endif

/**
 * @test AssertFormatError
 * @brief Tests an error in a message format of SL_ASSERT built at run time.
 *
 * @given A logger instance and a format with two placeholders built at run
 *        time.
 * @when SL_ASSERT fails with it and one argument.
 * @then The line keeps the condition and the place, and says what is wrong
 *       with the format in place of the message.
 */
TEST_F(MacrosTest, AssertFormatError) {
  std::string format = "{} and {}";
  SL_ASSERT(logger(), ERROR, format.empty(), format, 1);
  EXPECT_TRUE(logger_->last_level == Level::ERROR);
  EXPECT_TRUE(logger_->last_message.starts_with(
      "Assertion failed: format.empty() (macros_test.cpp:"))
      << logger_->last_message;
  EXPECT_NE(logger_->last_message.find("): Format error: "), std::string::npos)
      << logger_->last_message;
}

TEST_F(MacrosTest, CalculatedFormat) {
  // String literal format string
  SL_DEBUG(logger(), "ping => {}", "pong");
  EXPECT_TRUE(logger_->last_message == "ping => pong");

  // C-string format string
  static const char *c_string = "ping => {}";
  SL_DEBUG(logger(), c_string, "pong");
  EXPECT_TRUE(logger_->last_message == "ping => pong");

  // std::string_view format string
  std::string_view string_view("ping => {}");
  SL_DEBUG(logger(), string_view, "pong");
  EXPECT_TRUE(logger_->last_message == "ping => pong");

  // std::string format string
  std::string string("ping => {}");
  SL_DEBUG(logger(), string, "pong");
  EXPECT_TRUE(logger_->last_message == "ping => pong");
}

/**
 * @test CalculatedArgs
 * @brief Tests logging macros with dynamically calculated arguments.
 *
 * @given A logger instance.
 * @when Logging macros receive arguments generated by lambda functions.
 * @then The formatted log message should match the expected output.
 */
TEST_F(MacrosTest, CalculatedArgs) {
  // clang-format off

  // Lambda functions for generating values dynamically
  auto number = [](int i) { return "#" + std::to_string(i); };
  auto length = [](std::string s) { return std::to_string(s.length()); };

  // Logging messages using calculated values
  SL_DEBUG(logger(), "Numbers: {}, {}, {}", number(1), number(2), number(3));
  EXPECT_TRUE(logger_->last_message == "Numbers: #1, #2, #3");

  SL_DEBUG(logger(), "Lengths: {}, {}, {}", length("*"), length("**"), length("***"));
  EXPECT_TRUE(logger_->last_message == "Lengths: 1, 2, 3");

  // clang-format on
}

/**
 * @test StructuredBinding
 * @brief Tests logging macros with structured binding variables.
 *
 * @given A logger instance.
 * @when A structured binding variable is logged.
 * @then The formatted log message should match the expected output.
 */
TEST_F(MacrosTest, StructuredBinding) {
  struct {
    int x = 1;
  } a;

  // Using structured binding to extract value
  auto &[x] = a;

  // Logging the structured binding variable
  SL_DEBUG(logger(), "x: {}", x);
  EXPECT_TRUE(logger_->last_message == "x: 1");

  // Using a dynamically formatted string
  static const char *df = "x: {}";
  SL_DEBUG(logger(), df, x);
  EXPECT_TRUE(logger_->last_message == "x: 1");
}

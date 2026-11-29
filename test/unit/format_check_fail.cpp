/**
 * Copyright Quadrivium LLC
 * All Rights Reserved
 * SPDX-License-Identifier: Apache-2.0
 */

// Built by the tests in CMakeLists.txt with one of the FORMAT_CHECK_CASE_*
// macros: each such build has to fail at compile time. The same file with
// all the cases and SORALOG_NO_FORMAT_CHECK has to build, which shows that
// the failures come from the format check alone.

#include <soralog/macro.hpp>

namespace {

  struct FakeLogger {
    template <typename Format, typename... Args>
    void log(soralog::Level, const Format &, const Args &...) {}

    static soralog::Level level() {
      return soralog::Level::TRACE;
    }
  };

}  // namespace

void formatCheckFail(FakeLogger *logger, int number) {
#if defined(FORMAT_CHECK_CASE_MISSING_ARGUMENT)
  SL_INFO(logger, "Two placeholders, one argument: {} {}", number);
#endif
#if defined(FORMAT_CHECK_CASE_WRONG_TYPE)
  SL_INFO(logger, "Integer presentation of a string: {:d}", "string");
#endif
#if defined(FORMAT_CHECK_CASE_UNCLOSED_BRACE)
  SL_WARN(logger, R"(Unclosed brace: {)", number);
#endif
#if defined(FORMAT_CHECK_CASE_ASSERT_MESSAGE)
  SL_ASSERT(logger, ERROR, number > 0, "Two placeholders: {} {}", number);
#endif
#if defined(FORMAT_CHECK_CASE_RATE_LIMITED)
  SL_INFO_EVERY_N(logger, 10, "Two placeholders: {} {}", number);
#endif
  (void)logger;
  (void)number;
}

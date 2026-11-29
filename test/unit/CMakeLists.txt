#
# Copyright Soramitsu Co., 2021-2023
# Copyright Quadrivium Co., 2023
# All Rights Reserved
# SPDX-License-Identifier: Apache-2.0
#

add_library(libs4test INTERFACE)
target_link_libraries(libs4test INTERFACE
    logging_system
    sink_to_nowhere
    group
    logger
    )

addtest(assert_test
    assert_test.cpp
    )
target_link_libraries(assert_test
    libs4test
    sink_to_file
    )

addtest(circular_buffer_test
    circular_buffer_test.cpp
    )
target_link_libraries(circular_buffer_test
    libs4test
    )

addtest(clock_test
    clock_test.cpp
    )
target_link_libraries(clock_test
    sink
    )

addtest(event_queue_test
    event_queue_test.cpp
    )
target_link_libraries(event_queue_test
    sink
    )

addtest(file_writer_test
    file_writer_test.cpp
    )
target_link_libraries(file_writer_test
    sink_to_file
    )

addtest(group_test
    group_test.cpp
    )
target_link_libraries(group_test
    libs4test
    )

addtest(configurator_from_yaml_test
    configurator_from_yaml_test.cpp
    )
target_link_libraries(configurator_from_yaml_test
    configurator_yaml
    )

addtest(logger_test
    logger_test.cpp
    )
target_link_libraries(logger_test
    libs4test
    )

addtest(logging_system_test
    logging_system_test.cpp
    )
target_link_libraries(logging_system_test
    libs4test
    )

addtest(soralog_test
    soralog_test.cpp
    )
target_link_libraries(soralog_test
    soralog
    )

addtest(sink_to_console_test
    sink_to_console_test.cpp
    )
target_link_libraries(sink_to_console_test
    sink_to_console
    )

addtest(sink_to_file_test
    sink_to_file_test.cpp
    )
target_link_libraries(sink_to_file_test
    sink_to_file
    )

if (SYSLOG_SINK)
    addtest(sink_to_syslog_test
        sink_to_syslog_test.cpp
        )
    target_link_libraries(sink_to_syslog_test
        sink_to_syslog
        )
endif ()

if (EVENTLOG_SINK)
    addtest(sink_to_eventlog_test
        sink_to_eventlog_test.cpp
        )
    target_link_libraries(sink_to_eventlog_test
        sink_to_eventlog
        configurator_yaml
        )
endif ()

addtest(macros_test
    macros_test.cpp
    )
target_link_libraries(macros_test
    ${SORALOG_FMT_TARGET}
    )

addtest(rate_limit_test
    rate_limit_test.cpp
    )
target_link_libraries(rate_limit_test
    ${SORALOG_FMT_TARGET}
    )

addtest(simple_logger_test
    simple_logger_test.cpp
    )
target_link_libraries(simple_logger_test
    simple_logger
    )

addtest(source_location_test
    source_location_test.cpp
    )
target_link_libraries(source_location_test
    libs4test
    configurator_yaml
    )

addtest(util_test
    util_test.cpp
    )
target_link_libraries(util_test
    sink
    )

# A wrong format in a logging macro fails the build. Each case is built by
# its own test and has to fail; all of them with the check turned off have
# to build, so that the failures come from the check alone. The build of
# the latter is a test as well, which the failing ones require: a build
# that fails for another reason - the build directory, the generator -
# fails it too, and the others are not run.
set(format_check_cases
    MISSING_ARGUMENT WRONG_TYPE UNCLOSED_BRACE ASSERT_MESSAGE RATE_LIMITED)
add_library(format_check_unchecked OBJECT format_check_fail.cpp)
target_link_libraries(format_check_unchecked ${SORALOG_FMT_TARGET})
target_compile_definitions(format_check_unchecked PRIVATE SORALOG_NO_FORMAT_CHECK)
foreach (case IN LISTS format_check_cases)
  target_compile_definitions(format_check_unchecked PRIVATE FORMAT_CHECK_CASE_${case})
  string(TOLOWER ${case} case_name)
  set(target format_check_fails_${case_name})
  add_library(${target} OBJECT EXCLUDE_FROM_ALL format_check_fail.cpp)
  target_link_libraries(${target} ${SORALOG_FMT_TARGET})
  target_compile_definitions(${target} PRIVATE FORMAT_CHECK_CASE_${case})
  add_test(
      NAME ${target}
      COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR} --target ${target} --config $<CONFIG>
  )
  # The tests build in the same build directory: one at a time
  set_tests_properties(${target} PROPERTIES
      WILL_FAIL TRUE
      RESOURCE_LOCK build_directory
      FIXTURES_REQUIRED format_check_builds)
endforeach ()
add_test(
    NAME format_check_unchecked_builds
    COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR} --target format_check_unchecked --config $<CONFIG>
)
set_tests_properties(format_check_unchecked_builds PROPERTIES
    RESOURCE_LOCK build_directory
    FIXTURES_SETUP format_check_builds)

addtest(windows_macros_test
    windows_macros_test.cpp
    )
target_link_libraries(windows_macros_test
    soralog
    fallback_configurator
    )

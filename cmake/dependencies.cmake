#
# Copyright Soramitsu Co., 2021-2023
# Copyright Quadrivium Co., 2023
# All Rights Reserved
# SPDX-License-Identifier: Apache-2.0
#

if (${CMAKE_VERSION} VERSION_GREATER_EQUAL "3.27")
    cmake_policy(SET CMP0144 NEW)
endif ()

function(reg_dependency name)
    if (PACKAGE_MANAGER STREQUAL "hunter")
        hunter_add_package(${name})
    endif ()
    find_package(${name} CONFIG REQUIRED)
endfunction()


reg_dependency(yaml-cpp)
# yaml-cpp exports a namespaced target since 0.8.0, a plain one before
if (TARGET yaml-cpp::yaml-cpp)
    set(SORALOG_YAML_CPP_TARGET yaml-cpp::yaml-cpp)
else ()
    set(SORALOG_YAML_CPP_TARGET yaml-cpp)
endif ()

reg_dependency(fmt)
# The compiled fmt unless the header-only one is asked for, or is the only one
# there, as with Conan's fmt/*:header_only. fmt::fmt-header-only passes
# FMT_HEADER_ONLY to the consumers: a program must not mix the two
if (SORALOG_FMT_HEADER_ONLY)
    if (NOT TARGET fmt::fmt-header-only)
        message(FATAL_ERROR
            "SORALOG_FMT_HEADER_ONLY is ON, but fmt has no target fmt::fmt-header-only")
    endif ()
    set(SORALOG_FMT_TARGET fmt::fmt-header-only)
elseif (TARGET fmt::fmt)
    set(SORALOG_FMT_TARGET fmt::fmt)
elseif (TARGET fmt::fmt-header-only)
    message(STATUS "fmt has no compiled target fmt::fmt: header-only fmt is used")
    set(SORALOG_FMT_TARGET fmt::fmt-header-only)
else ()
    message(FATAL_ERROR "fmt has neither fmt::fmt nor fmt::fmt-header-only")
endif ()
message(STATUS "fmt target: ${SORALOG_FMT_TARGET}")

# Portable thread linking: -pthread where needed, nothing where libc has it
set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)

if (BUILD_TESTS)
    reg_dependency(GTest)
endif()

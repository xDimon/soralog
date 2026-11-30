#
# Copyright Soramitsu Co., 2021-2023
# Copyright Quadrivium Co., 2023
# All Rights Reserved
# SPDX-License-Identifier: Apache-2.0
#

# Comparison of soralog with other loggers: one executable per logger,
# same load generator and options; see docs/benchmark.

find_package(spdlog CONFIG REQUIRED)
find_package(quill CONFIG REQUIRED)
find_package(BqLog CONFIG REQUIRED)
find_package(Boost CONFIG REQUIRED COMPONENTS log)

add_executable(compare_soralog compare_soralog.cpp)
target_link_libraries(compare_soralog soralog)
target_compile_definitions(compare_soralog PRIVATE
    SORALOG_VERSION="${PROJECT_VERSION}")

add_executable(compare_spdlog compare_spdlog.cpp)
target_link_libraries(compare_spdlog spdlog::spdlog)

add_executable(compare_quill compare_quill.cpp)
target_link_libraries(compare_quill quill::quill)

add_executable(compare_bqlog compare_bqlog.cpp)
target_link_libraries(compare_bqlog bqlog::BqLog)

add_executable(compare_boost_log compare_boost_log.cpp)
target_link_libraries(compare_boost_log Boost::log)

# fmtlog is not in vcpkg: its release tag, and the fmt release it bundles as
# a git submodule (not in the tag's archive), header-only. fmtlog has no
# version macro, so the version comes from here.
include(FetchContent)
set(FMTLOG_VERSION 2.3.0)
set(FMTLOG_FMT_VERSION 11.1.3)
FetchContent_Declare(fmtlog
    URL https://github.com/MengRao/fmtlog/archive/refs/tags/v${FMTLOG_VERSION}.tar.gz
    URL_HASH SHA256=769dee37a6375e2c4784c936c7191aaa755e669ef9ed311c412153305878ba56
    SOURCE_SUBDIR none)
FetchContent_Declare(fmtlog_fmt
    URL https://github.com/fmtlib/fmt/archive/refs/tags/${FMTLOG_FMT_VERSION}.tar.gz
    URL_HASH SHA256=67cd23ea86ccc359693e2ce1ba8d1bab533c02d743c09b15f3131102d0c2fc1c
    SOURCE_SUBDIR none)
FetchContent_MakeAvailable(fmtlog fmtlog_fmt)

add_executable(compare_fmtlog compare_fmtlog.cpp)
target_include_directories(compare_fmtlog PRIVATE
    ${fmtlog_SOURCE_DIR} ${fmtlog_fmt_SOURCE_DIR}/include)
target_compile_definitions(compare_fmtlog PRIVATE
    FMTLOG_HEADER_ONLY FMT_HEADER_ONLY FMTLOG_BLOCK=1
    FMTLOG_VERSION="${FMTLOG_VERSION}")
find_package(Threads REQUIRED)
target_link_libraries(compare_fmtlog Threads::Threads)

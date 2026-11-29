#
# Copyright Quadrivium LLC
# All Rights Reserved
# SPDX-License-Identifier: Apache-2.0
#

add_executable(example_11
    main.cpp
)
target_include_directories(example_11
    PRIVATE ${CMAKE_SOURCE_DIR}/include
)
target_link_libraries(example_11
    soralog::soralog
    soralog::simple
)

#
# Copyright Quadrivium LLC
# All Rights Reserved
# SPDX-License-Identifier: Apache-2.0
#

add_executable(example_01
    main.cpp
)
target_include_directories(example_01
    PRIVATE ${CMAKE_SOURCE_DIR}/include
)
target_link_libraries(example_01
    soralog::soralog
    soralog::simple
)

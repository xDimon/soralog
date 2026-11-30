/**
 * Copyright Quadrivium LLC
 * All Rights Reserved
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <cstdint>
#include <string_view>

namespace soralog {

  /**
   * @brief The place of a logging call: a file and a line in it.
   *
   * The logging macros keep one of these per call, in static storage. An
   * event copies the line and the pointer to the name of the file, not the
   * name: a sink may write the line long after the call, and the name must
   * still be there - in static storage, as __FILE__ is.
   */
  struct SourceLocation {
    std::string_view file;  ///< Name of the file, without the directories.
    uint32_t line;          ///< Line in the file.
  };

  namespace detail {

    /// The name of a file, without the directories of the path to it.
    constexpr std::string_view file_name(std::string_view path) {
      auto slash = path.find_last_of("/\\");
      return slash == std::string_view::npos ? path : path.substr(slash + 1);
    }

    /// The place of a call from __FILE__ and __LINE__. A function, not a
    /// braced initializer: its comma is in parentheses, so that a macro
    /// using it can be an argument of another macro.
    constexpr SourceLocation source_location(std::string_view path,
                                             uint32_t line) {
      return {.file = file_name(path), .line = line};
    }

  }  // namespace detail

}  // namespace soralog

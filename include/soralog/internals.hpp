/**
 * Copyright Quadrivium LLC
 * All Rights Reserved
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <fmt/format.h>
#include <chrono>
#include <ctime>
#include <string>
#include <string_view>
#include <type_traits>

namespace soralog::detail {

  using namespace std::chrono_literals;

  inline std::tm localtime(std::time_t t) {
    std::tm out{};
#ifdef _WIN32
    localtime_s(&out, &t);
#else
    localtime_r(&t, &out);
#endif
    return out;
  }

  // string literal
  template <typename Char, std::size_t N>
  constexpr fmt::basic_string_view<Char> compile_string_to_view(
  // NOLINTNEXTLINE(cppcoreguidelines-avoid-c-arrays,hicpp-avoid-c-arrays,modernize-avoid-c-arrays)
  const Char (&s)[N]) {
    return {s, N > 0 ? N - 1 : 0};
  }

  // std::string_view
  template <typename Char>
  constexpr fmt::basic_string_view<Char> compile_string_to_view(
      std::basic_string_view<Char> s) {
    return {s.data(), s.size()};
  }

  // const Char* / Char* (but NOT arrays)
  template <typename Ptr>
    requires(std::is_pointer_v<std::remove_reference_t<Ptr>>
             and std::is_same_v<std::remove_cv_t<std::remove_pointer_t<
                                   std::remove_reference_t<Ptr>>>,
                               char>)
  inline fmt::basic_string_view<char> compile_string_to_view(Ptr s) {
    const char *p = s;
    return p ? fmt::string_view(p, std::char_traits<char>::length(p))
             : fmt::string_view();
  }

  // std::string / std::basic_string
  template <typename Char, typename Traits, typename Alloc>
  inline fmt::basic_string_view<Char> compile_string_to_view(
      const std::basic_string<Char, Traits, Alloc> &s) {
    return {s.data(), s.size()};
  }

  // Which formats of the logging macros are checked at compile time.
  //
  // A format written as a string literal is checked by fmt against the
  // argument types, as `fmt::format()` checks its format. Other formats -
  // kept in variables or built at run time - are not checked: the event
  // reports their errors, as before.

  /// The format is a `const char[N]`, which a string literal always is.
  template <typename Format>
  constexpr bool is_const_char_array_v =
      std::is_array_v<std::remove_reference_t<Format>>
      and std::is_same_v<std::remove_extent_t<std::remove_reference_t<Format>>,
                         const char>;

  /// The spelling of a macro argument, as `#` gives it, is a string literal,
  /// maybe in parentheses: "...", R"(...)" or a concatenation of them.
  ///
  /// A `const char[N]` variable has the type of a literal, but fmt can check
  /// it at compile time only if it is constexpr; the spelling tells literals
  /// apart, so that formats kept in `static const char[]` still compile.
  constexpr bool is_string_literal_spelling(std::string_view spelling) {
    std::size_t i = 0;
    while (i < spelling.size() and (spelling[i] == '(' or spelling[i] == ' ')) {
      ++i;
    }
    if (i < spelling.size() and spelling[i] == 'R') {
      ++i;
    }
    return i < spelling.size() and spelling[i] == '"';
  }

}  // namespace soralog::detail

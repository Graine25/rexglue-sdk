/**
 * @file        tests/rex_test.h
 * @brief       Test case registration through noexcept initializers
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_tostring.hpp>
#include <catch2/reporters/catch_reporter_registrars.hpp>

#include <format>
#include <string>
#include <vector>

namespace Catch {

template <>
struct StringMaker<std::vector<unsigned char>> {
  static std::string convert(const std::vector<unsigned char>& bytes) {
    std::string text = std::format("{} bytes:", bytes.size());
    for (const unsigned char byte : bytes) {
      text += std::format(" {:02x}", byte);
    }
    return text;
  }
};

}  // namespace Catch

namespace rex::test {

#if defined(__has_feature)
#if __has_feature(thread_sanitizer)
inline constexpr bool kThreadSanitizer = true;
#else
inline constexpr bool kThreadSanitizer = false;
#endif
#else
inline constexpr bool kThreadSanitizer = false;
#endif

template <typename ListenerType>
Catch::ListenerRegistrar<ListenerType> RegisterListener(Catch::StringRef name) noexcept {
  return Catch::ListenerRegistrar<ListenerType>(name);
}

}  // namespace rex::test

#define REX_TEST_CASE_IMPL(Name, Register, ...)                                        \
  static void Name();                                                                  \
  CATCH_INTERNAL_START_WARNINGS_SUPPRESSION                                            \
  CATCH_INTERNAL_SUPPRESS_GLOBALS_WARNINGS                                             \
  CATCH_INTERNAL_SUPPRESS_UNUSED_VARIABLE_WARNINGS                                     \
  namespace {                                                                          \
  ::Catch::AutoReg Register() noexcept {                                               \
    return ::Catch::AutoReg(::Catch::makeTestInvoker(&Name), CATCH_INTERNAL_LINEINFO,  \
                            ::Catch::StringRef(), ::Catch::NameAndTags{__VA_ARGS__});  \
  }                                                                                    \
  const ::Catch::AutoReg INTERNAL_CATCH_UNIQUE_NAME(rex_test_registrar_) = Register(); \
  }                                                                                    \
  CATCH_INTERNAL_STOP_WARNINGS_SUPPRESSION                                             \
  static void Name()

#define REX_TEST_CASE_METHOD_IMPL(Name, Register, Fixture, ...)                             \
  CATCH_INTERNAL_START_WARNINGS_SUPPRESSION                                                 \
  CATCH_INTERNAL_SUPPRESS_GLOBALS_WARNINGS                                                  \
  CATCH_INTERNAL_SUPPRESS_UNUSED_VARIABLE_WARNINGS                                          \
  namespace {                                                                               \
  struct Name : Fixture {                                                                   \
    void test();                                                                            \
  };                                                                                        \
  ::Catch::AutoReg Register() noexcept {                                                    \
    return ::Catch::AutoReg(::Catch::makeTestInvoker(&Name::test), CATCH_INTERNAL_LINEINFO, \
                            #Fixture##_catch_sr, ::Catch::NameAndTags{__VA_ARGS__});        \
  }                                                                                         \
  const ::Catch::AutoReg INTERNAL_CATCH_UNIQUE_NAME(rex_test_registrar_) = Register();      \
  }                                                                                         \
  CATCH_INTERNAL_STOP_WARNINGS_SUPPRESSION                                                  \
  void Name::test()

#define REX_TEST_CASE(...)                                  \
  REX_TEST_CASE_IMPL(INTERNAL_CATCH_UNIQUE_NAME(rex_test_), \
                     INTERNAL_CATCH_UNIQUE_NAME(rex_test_register_), __VA_ARGS__)

#define REX_TEST_CASE_METHOD(Fixture, ...)                         \
  REX_TEST_CASE_METHOD_IMPL(INTERNAL_CATCH_UNIQUE_NAME(rex_test_), \
                            INTERNAL_CATCH_UNIQUE_NAME(rex_test_register_), Fixture, __VA_ARGS__)

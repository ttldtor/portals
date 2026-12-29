// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
// Standalone early gate: compile this file and link only the SDK's existing
// src/text/floating_parse.cpp object; include paths: include, src/text and
// vendor/fast_float/include. No complete SDK, renderer or terminal is needed.
// A preexisting macro must survive private namespace isolation unchanged.
#define fast_float 731
#include "floating_parse_portable.hpp"
#if fast_float != 731
#  error The private parser did not restore the caller's fast_float macro
#endif
#undef fast_float
#include <portals/detail/floating_parse.hpp>
#include <portals/ui_model_form.hpp>

#include <array>
#include <bit>
#include <cerrno>
#include <clocale>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <new>
#include <string>
#include <string_view>
#include <type_traits>

namespace {
bool trackAllocations{};
std::size_t allocationCount{};
int failures{};
std::size_t checks{};

void check(bool condition, const char *description) {
  ++checks;

  if (!condition) {
    ++failures;
    std::fprintf(stderr, "FAIL: %s\n", description);
  }
}

template <class Value> using Bits = std::conditional_t<std::same_as<Value, float>, std::uint32_t, std::uint64_t>;

template <class Value> bool sameValue(Value left, Value right) {
  if (std::isnan(left) || std::isnan(right)) {
    return std::isnan(left) && std::isnan(right);
  }

  return std::bit_cast<Bits<Value>>(left) == std::bit_cast<Bits<Value>>(right);
}

template <class Value> void exact(std::string_view text, Value expected, std::size_t consumed) {
  for (const bool portable : {false, true}) {
    Value value = Value{23};
    const auto *first = text.data();
    const auto *last = first + text.size();
    const auto before = allocationCount;

    errno = EDOM;
    trackAllocations = true;

    const auto parsed = portable ? portals::detail::parseFloatingPointPortable(first, last, value)
                                 : portals::detail::parseFloatingPoint(first, last, value);

    trackAllocations = false;

    check(parsed.ec == std::errc{} && parsed.ptr == first + consumed, "successful parse and exact suffix pointer");
    check(sameValue(value, expected), "correctly rounded value, including signed zero");
    check(errno == EDOM, "conversion leaves errno unchanged");
    check(allocationCount == before, "conversion does not allocate");
  }
}

template <class Value> void invalid(std::string_view text, std::errc error, std::size_t consumed) {
  for (const bool portable : {false, true}) {
    Value value = Value{-23.5};
    const auto before = std::bit_cast<Bits<Value>>(value);
    const auto count = allocationCount;
    const auto *first = text.data();

    errno = EDOM;
    trackAllocations = true;

    const auto parsed = portable ? portals::detail::parseFloatingPointPortable(first, first + text.size(), value)
                                 : portals::detail::parseFloatingPoint(first, first + text.size(), value);

    trackAllocations = false;

    check(parsed.ec == error && parsed.ptr == first + consumed, "error classification and exact suffix pointer");
    check(std::bit_cast<Bits<Value>>(value) == before, "invalid/range parse preserves the caller's value");
    check(errno == EDOM && allocationCount == count, "error path preserves errno and does not allocate");
  }
}

template <class Value> void grammarAndBounds() {
  for (const auto text : {"", "+1", " 1", "\t1", ".", "-", "--1", "e3"}) {
    invalid<Value>(text, std::errc::invalid_argument, 0);
  }

  exact<Value>("0", Value{0}, 1);
  exact<Value>("-0", -Value{0}, 2);
  exact<Value>("1.5", Value{1.5}, 3);
  exact<Value>("-.5", Value{-0.5}, 3);
  exact<Value>("1e+2", Value{100}, 4);
  exact<Value>("1.e2tail", Value{100}, 4);
  exact<Value>("1e", Value{1}, 1);
  exact<Value>("1e-", Value{1}, 1);
  exact<Value>("1,5", Value{1}, 1);
  exact<Value>("0x1p2", Value{0}, 1);
  exact<Value>("inf!", std::numeric_limits<Value>::infinity(), 3);
  exact<Value>("-INFINITY!", -std::numeric_limits<Value>::infinity(), 9);
  exact<Value>("nan(payload)!", std::numeric_limits<Value>::quiet_NaN(), 12);
  invalid<Value>("1e9999", std::errc::result_out_of_range, 6);
  invalid<Value>("-1e-9999tail", std::errc::result_out_of_range, 8);

  // The range ends before a valid-looking suffix, not at a terminating NUL.
  const std::array<char, 5> bounded{'1', '.', '5', 'e', '9'};

  exact<Value>(std::string_view(bounded.data(), 3), Value{1.5}, 3);

  const std::array<char, 4> embedded{'2', '\0', 'e', '9'};

  exact<Value>(std::string_view(embedded.data(), embedded.size()), Value{2}, 1);
}

template <class Value> void roundTrips() {
  std::array<char, 64> buffer{};
  Bits<Value> bits = 1;

  for (std::size_t index = 0; index < 2048; ++index) {
    // Deterministic format coverage, not a random generator or benchmark.
    bits = bits * Bits<Value>{1664525} + Bits<Value>{1013904223};

    const auto value = std::bit_cast<Value>(bits);

    if (!std::isfinite(value)) {
      continue;
    }

    const auto printed = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);

    check(printed.ec == std::errc{}, "round-trip formatting fits the documented float bound");

    if (printed.ec == std::errc{}) {
      const auto count = static_cast<std::size_t>(printed.ptr - buffer.data());

      exact<Value>(std::string_view(buffer.data(), count), value, count);
    }
  }
}

#if !defined(__APPLE__) || !defined(_LIBCPP_VERSION)
template <class Value> void standardAgreement() {
  for (const auto text :
       {"1.25", "-0", "1e", "1e+", "1.e-2tail", "+1", " 2", "1,5", "inf", "NaN(x)", "1e9999", "1e-9999",
        "2.2250738585072014e-308", "4.9406564584124654e-324", "1.7976931348623157e308", "1.000000059604644775390625"}) {
    const std::string_view view(text);
    Value standard = Value{29};
    Value portable = standard;

    const auto expected = std::from_chars(view.data(), view.data() + view.size(), standard);
    const auto actual = portals::detail::parseFloatingPointPortable(view.data(), view.data() + view.size(), portable);

    check(actual.ec == expected.ec && actual.ptr == expected.ptr &&
            (actual.ec != std::errc{} || sameValue(portable, standard)),
          "portable backend agrees with native standard grammar and rounding");
  }
}
#endif

template <class Value>
concept StandardFormNumber = requires(Value value, char *output, const char *input) {
  std::to_chars(output, output, value);
  std::from_chars(input, input, value);
};

template <class Value> void optionalFormContract() {
  static_assert(portals::ui::detail::DefaultFormScalar<Value> == StandardFormNumber<Value>);

  if constexpr (portals::ui::detail::DefaultFormScalar<Value>) {
    check(portals::ui::detail::parseFormScalar<Value>("4.5").value_or(0) == Value{4.5},
          "other floating types retain their original supported standard form route");
  }
}

void formContract() {
  static_assert(portals::ui::detail::DefaultFormScalar<float>);
  static_assert(portals::ui::detail::DefaultFormScalar<double>);
  static_assert(portals::ui::detail::DefaultFormScalar<int>);
  static_assert(!portals::ui::detail::DefaultFormScalar<bool>);
  optionalFormContract<long double>();
  check(portals::ui::detail::parseFormScalar<float>("1.5").value_or(0) == 1.5F,
        "public float form codec uses the compatible numeric route");
  check(portals::ui::detail::parseFormScalar<double>("-2.5e2").value_or(0) == -250.0,
        "public double form codec uses the compatible numeric route");
  check(portals::ui::detail::parseFormScalar<int>("42").value_or(0) == 42,
        "integral form codec retains its standard route");
  for (const auto text : {"+1", "1tail", " 1", "nan", "inf", "1e9999", "1e-9999"}) {
    check(!portals::ui::detail::parseFormScalar<double>(text), "form codec retains full-consumption/finite policy");
  }
}
} // namespace

void *operator new(std::size_t count) {
  if (trackAllocations) {
    ++allocationCount;
  }

  if (auto *memory = std::malloc(count ? count : 1)) {
    return memory;
  }

  throw std::bad_alloc();
}

void *operator new[](std::size_t count) {
  return ::operator new(count);
}

void operator delete(void *memory) noexcept {
  std::free(memory);
}

void operator delete[](void *memory) noexcept {
  std::free(memory);
}

void operator delete(void *memory, std::size_t) noexcept {
  std::free(memory);
}

void operator delete[](void *memory, std::size_t) noexcept {
  std::free(memory);
}

int main() {
  grammarAndBounds<float>();
  grammarAndBounds<double>();
  exact<double>("2.2250738585072014e-308", std::numeric_limits<double>::min(), 23);
  exact<double>("4.9406564584124654e-324", std::numeric_limits<double>::denorm_min(), 23);
  exact<double>("1.7976931348623157e308", std::numeric_limits<double>::max(), 22);
  exact<float>("1.401298464324817e-45", std::numeric_limits<float>::denorm_min(), 21);
  exact<float>("1.000000059604644775390625", 1.0F, 26);
  exact<float>("1.000000178813934326171875", std::bit_cast<float>(std::uint32_t{0x3f800002}), 26);

  constexpr std::string_view DOUBLE_TIE_EVEN = "1.00000000000000011102230246251565404236316680908203125";
  constexpr std::string_view DOUBLE_TIE_ODD = "1.00000000000000033306690738754696212708950042724609375";
  constexpr std::string_view HALF_SUBNORMAL = "2.4703282292062327e-324";

  exact<double>(DOUBLE_TIE_EVEN, 1.0, DOUBLE_TIE_EVEN.size());
  exact<double>(DOUBLE_TIE_ODD, std::bit_cast<double>(std::uint64_t{0x3ff0000000000002}), DOUBLE_TIE_ODD.size());
  invalid<double>(HALF_SUBNORMAL, std::errc::result_out_of_range, HALF_SUBNORMAL.size());
  roundTrips<float>();
  roundTrips<double>();
#if !defined(__APPLE__) || !defined(_LIBCPP_VERSION)
  standardAgreement<float>();
  standardAgreement<double>();
#endif
  formContract();

  const std::string originalLocale = std::setlocale(LC_NUMERIC, nullptr);
  bool changedLocale{};

  for (const auto *name : {"de_DE.UTF-8", "fr_FR.UTF-8", "German_Germany.1252", "French_France.1252"}) {
    if (std::setlocale(LC_NUMERIC, name)) {
      changedLocale = true;
      grammarAndBounds<double>();

      break;
    }
  }

  std::setlocale(LC_NUMERIC, originalLocale.c_str());

  const std::string longMantissa = "1." + std::string(6000, '0') + "1";
  const std::string longExponent = "1e" + std::string(6000, '9');

  exact<double>(longMantissa, 1.0, longMantissa.size());
  invalid<double>(longExponent, std::errc::result_out_of_range, longExponent.size());
  std::printf("Floating parser contracts: %zu checks, %d failures; non-C locale: %s\n", checks, failures,
              changedLocale ? "checked" : "unavailable (ASCII grammar checked)");

  return failures ? 1 : 0;
}

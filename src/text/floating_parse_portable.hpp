// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#pragma once

#include <charconv>
#include <concepts>
// Keep the private implementation independent of an application's separately
// linked fast_float version, without changing upstream source bytes or macros.
#pragma push_macro("fast_float")
#undef fast_float
#define fast_float portals_fast_float_v9_0_2
#include <fast_float/fast_float.h>
#pragma pop_macro("fast_float")

namespace portals::detail {
// This backend is private and directly exercised by the focused contract test.
// fast_float writes zero/infinity on range errors; the standard interface must
// instead preserve the caller's value until the conversion succeeds.
template <class Value>
  requires(std::same_as<Value, float> || std::same_as<Value, double>)
std::from_chars_result parseFloatingPointPortable(const char *first, const char *last, Value &value) noexcept {
  Value parsedValue{};

  const auto parsed =
    portals_fast_float_v9_0_2::from_chars(first, last, parsedValue, portals_fast_float_v9_0_2::chars_format::general);

  if (parsed.ec == std::errc{}) {
    value = parsedValue;
  }

  return {parsed.ptr, parsed.ec};
}
} // namespace portals::detail

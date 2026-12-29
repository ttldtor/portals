// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/detail/floating_parse.hpp>

#if defined(__APPLE__) && defined(_LIBCPP_VERSION)
#  include "floating_parse_portable.hpp"
#endif

namespace portals::detail {
namespace {
template <class Value>
std::from_chars_result parseFloatingPointImpl(const char *first, const char *last, Value &value) noexcept {
#if defined(__APPLE__) && defined(_LIBCPP_VERSION)
  // Apple's floating from_chars symbols require macOS 26, unlike the rest of
  // the SDK. Keep older deployment targets independent of those runtime symbols.
  return parseFloatingPointPortable(first, last, value);
#else
  Value parsedValue{};

  const auto parsed = std::from_chars(first, last, parsedValue, std::chars_format::general);

  // Some standard-library versions publish zero/infinity on range errors.
  // Preserve the adapter's error contract without changing native parsing.
  if (parsed.ec == std::errc{}) {
    value = parsedValue;
  }

  return parsed;
#endif
}
} // namespace

std::from_chars_result parseFloatingPoint(const char *first, const char *last, float &value) noexcept {
  return parseFloatingPointImpl(first, last, value);
}

std::from_chars_result parseFloatingPoint(const char *first, const char *last, double &value) noexcept {
  return parseFloatingPointImpl(first, last, value);
}
} // namespace portals::detail

// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#pragma once

#include <charconv>

namespace portals::detail {
/// @cond INTERNAL
/** @brief Parse one general-format ASCII float without allocation or locale state.
 * @param first Beginning of the valid borrowed character range.
 * @param last End of that same range; it may equal first.
 * @param value Receives the rounded value only on success; errors leave it unchanged.
 * @return Standard from_chars pointer/error semantics, including partial consumption.
 */
std::from_chars_result parseFloatingPoint(const char *first, const char *last, float &value) noexcept;

/** @brief Parse one general-format ASCII double without allocation or locale state.
 * @param first Beginning of the valid borrowed character range.
 * @param last End of that same range; it may equal first.
 * @param value Receives the rounded value only on success; errors leave it unchanged.
 * @return Standard from_chars pointer/error semantics, including partial consumption.
 */
std::from_chars_result parseFloatingPoint(const char *first, const char *last, double &value) noexcept;
/// @endcond
} // namespace portals::detail

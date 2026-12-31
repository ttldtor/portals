// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#pragma once
#include <concepts>
#include <portals/progress_effect.hpp>
#include <portals/ui_construction.hpp>
#include <type_traits>
#include <utility>

namespace portals::ui {
/** @brief Construct a themed native progress surface; time and preparation remain explicit.
 * @param options Owning width, finite cell budget and glyph policy.
 * @param policy Ordinary owning layout constraints.
 * @return Cold single-use recipe with ProgressEffect style identity; no timer or work is retained.
 */
inline Description<ProgressEffect> progressEffect(ProgressEffectOptions options = {},
                                                  SizePolicy policy = DEFAULT_CONTENT_POLICY) {
  return custom<ProgressEffect>(options, policy).style({.type = "ProgressEffect"});
}

/** @brief Observe a themed progress surface without owning its mounted widget.
 * @tparam Reference Exactly Ref<ProgressEffect>; deduction keeps empty-brace options unambiguous.
 * @param reference Weak observation published after complete successful mount.
 * @param options Owning preparation policy.
 * @param policy Owning ordinary layout constraints.
 * @return Cold single-use recipe with the same preparation and theme contracts.
 */
template <class Reference>
  requires std::same_as<std::remove_cvref_t<Reference>, Ref<ProgressEffect>>
inline Description<ProgressEffect> progressEffect(Reference &&reference, ProgressEffectOptions options = {},
                                                  SizePolicy policy = DEFAULT_CONTENT_POLICY) {
  return progressEffect(options, policy).reference(std::forward<Reference>(reference));
}
} // namespace portals::ui

// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/masked_input.hpp>
static_assert(std::derived_from<portals::MaskedInput, portals::LineEdit>);
static_assert(sizeof(portals::MaskedInput) == sizeof(portals::LineEdit));
static_assert(requires(portals::MaskedInput &edit) {
  edit.text();
  edit.cursor();
  edit.anchor();
});

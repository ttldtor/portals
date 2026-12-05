// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/input_mask.hpp>
static_assert(requires { portals::InputMask::compile("AA-9999"); });
static_assert(std::is_nothrow_copy_constructible_v<portals::MaskFailure>);

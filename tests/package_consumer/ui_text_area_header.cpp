// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
// Include order is the regression under test.
// clang-format off
#include <portals/ui_text_document.hpp>
#include <portals/ui_text_area.hpp>
// clang-format on

static_assert(requires(std::shared_ptr<portals::FiniteTextDocument> document) { portals::ui::textArea(document); });

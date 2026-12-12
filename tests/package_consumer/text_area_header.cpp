// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/ui_text_area.hpp>
#include <portals/ui_text_document.hpp>

static_assert(requires(std::shared_ptr<portals::FiniteTextDocument> document) { portals::ui::textArea(document); });

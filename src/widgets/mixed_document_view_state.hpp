// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#pragma once

#include "mixed_document_projection.hpp"
#include <portals/mixed_document_view.hpp>

namespace portals::ui::detail {
struct SceneActivity;
}

namespace portals::detail {
struct MixedViewState {
  SourceCredit credit;
  WidthPolicy width;
  MixedDocumentViewConfig config;
  ControlStyle style;
  CellSize size;
  bool focused{};
  std::optional<GraphemeText> focusMark;
  std::optional<GraphemeText> errorCaption;
  std::shared_ptr<MixedDocumentSource> source;
  std::shared_ptr<const MixedProjectionFrame> frame;
  std::shared_ptr<ui::detail::SceneActivity> activity;
  MixedDocumentViewStatus status;
  std::uint64_t serial{1};
  std::int64_t rows{};
  std::optional<MixedAnchor> reveal;
  bool home{};
  bool tail{};
  std::size_t selectedLink{};
  bool paintPending{};
};

struct MixedViewAccess {
  static MixedViewState &state(MixedDocumentView &view) {
    return *view.state_;
  }

  static const MixedViewState &state(const MixedDocumentView &view) {
    return *view.state_;
  }

  static std::shared_ptr<MixedViewState> shared(MixedDocumentView &view) {
    return view.state_;
  }
};
} // namespace portals::detail

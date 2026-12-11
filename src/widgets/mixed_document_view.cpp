// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include "mixed_document_view_state.hpp"
#include <portals/canvas.hpp>

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace portals {
MixedDocumentView::MixedDocumentView(WidthPolicy width, MixedDocumentViewConfig config, ControlStyle style)
    : SizedWidget(DEFAULT_VIEWPORT_POLICY), state_(std::make_shared<detail::MixedViewState>()) {
  if (!config.maxFrameCells || !config.maxFrameBytes || !config.maxClusterBytes || !config.workBytes ||
      !config.workerQuanta || config.maxPendingRows <= 0 || config.imageMaxWidth < 0) {
    throw std::invalid_argument("Invalid mixed document capacities");
  }

  state_->width = width;
  state_->config = config;
  state_->style = style;
  state_->focusMark = GraphemeText::from(">", width).value();
  state_->errorCaption = GraphemeText::from("Unable to prepare document.", width).value();
}

MixedDocumentView::~MixedDocumentView() = default;

std::expected<CellSize, TreeError> MixedDocumentView::measure(CellSize available) {
  return CellSize{std::max(0, available.width), std::max(0, available.height)};
}

std::expected<void, TreeError> MixedDocumentView::arrange(CellRect local) {
  state_->size = local.size();

  return {};
}

ComputedStyle MixedDocumentView::styleDefaults() const {
  ComputedStyle result;

  result.normal = state_->style.normal;
  result.focused = state_->style.focused;
  result.disabled = state_->style.disabled;

  return result;
}

std::expected<void, TreeError> MixedDocumentView::paint(PaintContext &context) {
  const auto &state = *state_;
  const auto area = CellRect::from({}, state.size);

  if (!area || area->empty()) {
    return {};
  }

  const auto body = computedStyle() ? computedStyle()->normal : state.style.normal;
  const RenderCommand background = FillCommand{*area, *area, body};
  auto painted = context.submit(std::span(&background, 1));

  if (!painted) {
    return painted;
  }

  if (state.focused && state.focusMark) {
    const auto focused = computedStyle() ? computedStyle()->focused : state.style.focused;
    const RenderCommand marker = TextCommand{{0, 0}, *state.focusMark, *area, focused};

    painted = context.submit(std::span(&marker, 1));

    if (!painted) {
      return painted;
    }
  }

  const bool matchingSource =
    state.frame && state.source && state.frame->intent.request.resource == state.source->resource();

  if (!matchingSource || state.size.width <= 1 || state.frame->intent.width != state.width) {
    if (!state.frame && state.status.error && state.errorCaption && state.size.width > 1) {
      const RenderCommand error = TextCommand{{1, 0}, *state.errorCaption, *area, body};

      return context.submit(std::span(&error, 1));
    }

    return {};
  }

  const auto clip = CellRect::from({1, 0}, {state.size.width - 1, state.size.height});
  const auto &frame = *state.frame;
  const auto count = std::min(frame.rows.size(), static_cast<std::size_t>(state.size.height));
  detail::MixedLinkGroups links;
  const auto selection =
    frame.intent.request.revision.dataRevision == state.status.revision ? state.selectedLink : std::nullopt;

  for (std::size_t index = 0; index < count;) {
    const auto y = static_cast<std::int32_t>(index);

    if (const auto *text = std::get_if<detail::MixedProjectionTextRow>(&frame.rows[index])) {
      if (text->rowBackground) {
        auto rowStyle = body;
        rowStyle.background = *text->rowBackground;
        const auto row = CellRect::from({1, y}, {state.size.width - 1, 1});
        const RenderCommand fill = FillCommand{*row, *clip, rowStyle};

        painted = context.submit(std::span(&fill, 1));
        if (!painted) {
          return painted;
        }
      }

      for (const auto &run : text->runs) {
        auto style = run.style == CellStyle{} ? body : run.style;
        const auto linkIndex = links.visit(run.link);

        if (run.link) {
          style.underline = true;

          if (state.focused && linkIndex == selection) {
            style = computedStyle() ? computedStyle()->selected : state.style.focused;
            style.underline = true;
          }
        }

        const RenderCommand command =
          TextCommand{{1 + run.column, y}, text->text, *clip, style, 0, run.first, run.count};

        painted = context.submit(std::span(&command, 1));

        if (!painted) {
          return painted;
        }
      }

      ++index;

      continue;
    }

    links.separate();

    const auto &image = std::get<detail::MixedProjectionImageRow>(frame.rows[index]);
    auto end = index + 1;

    while (end < count) {
      const auto *next = std::get_if<detail::MixedProjectionImageRow>(&frame.rows[end]);

      if (!next || next->block != image.block || next->image.id() != image.image.id() ||
          next->rowWithinImage != image.rowWithinImage + end - index) {
        break;
      }

      ++end;
    }

    auto *raster = context.rasterPaint();

    if (!raster) {
      return std::unexpected(TreeError::INVALID_GEOMETRY);
    }

    const auto geometry = raster->geometry();
    const auto &expected = frame.intent.geometry;

    // Keep the old owning frame while reflow prepares, but never submit pixels
    // under a different captured metric/domain revision.
    if (geometry.units_per_cell.width == expected.units_per_cell.width &&
        geometry.units_per_cell.height == expected.units_per_cell.height && geometry.revision == expected.revision &&
        geometry.resource_domain == expected.resource_domain && geometry.provenance == expected.provenance) {
      const auto originY = (static_cast<std::int64_t>(index) - static_cast<std::int64_t>(image.rowWithinImage)) *
                           geometry.units_per_cell.height;

      if (originY < std::numeric_limits<std::int32_t>::min() || originY > std::numeric_limits<std::int32_t>::max()) {
        return std::unexpected(TreeError::INVALID_GEOMETRY);
      }

      const auto originX = static_cast<std::int64_t>(geometry.units_per_cell.width) + image.horizontalOffset;

      if (originX > std::numeric_limits<std::int32_t>::max() || originX < 0) {
        return std::unexpected(TreeError::INVALID_GEOMETRY);
      }

      const auto imageClip = CellRect::from({1, y}, {state.size.width - 1, static_cast<std::int32_t>(end - index)});
      Canvas canvas(context, *imageClip);
      const auto submitted =
        canvas.image(image.image, {static_cast<std::int32_t>(originX), static_cast<std::int32_t>(originY),
                                   image.destination.width, image.destination.height});

      if (!submitted) {
        return std::unexpected(submitted.error().kind == RasterErrorKind::ALLOCATION_FAILURE
                                 ? TreeError::NO_MEMORY
                                 : TreeError::INVALID_GEOMETRY);
      }
    }

    index = end;
  }

  return {};
}

std::expected<MixedDocumentViewStatus, TreeError> mixedDocumentViewStatus(WidgetTree &tree,
                                                                          Node<MixedDocumentView> node) {
  MixedDocumentViewStatus status;
  const auto read = tree.read(node, [&](const MixedDocumentView &view) {
    status = detail::MixedViewAccess::state(view).status;
  });

  if (!read) {
    return std::unexpected(read.error());
  }

  return status;
}
} // namespace portals

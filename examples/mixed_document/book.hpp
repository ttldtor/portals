// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#pragma once

#include <portals/mixed_document.hpp>

#include <algorithm>
#include <array>
#include <new>
#include <optional>
#include <type_traits>

namespace mixed_document_example {
using namespace portals;

/** @brief Generated immutable document: literals and two already admitted RGB owners.
 * There is no whole-document buffer. Source callbacks copy small raw fragments
 * into the supplied builder; the SDK owns decoding, projection and publication.
 */
class GeneratedBook final : public MixedDocumentProvider {
public:
  ~GeneratedBook() override = default; ///< Release image aliases before returning the provider credit.
  static constexpr std::uint64_t REVISION = 1;
  static constexpr std::uint32_t BLOCKS = 48;
  static constexpr std::uint32_t FIRST_IMAGE = 7;
  static constexpr std::uint32_t SECOND_IMAGE = 27;
  static constexpr std::size_t CHUNK_BYTES = 256;

  /** @param root Shared source/raster/preparation ledger. @param images Predecoded RGB owners on that root.
   * @param text Emit ordinary placeholder paragraphs instead of image blocks.
   * @return Precharged provider, or a typed admission/allocation failure.
   */
  static std::expected<std::shared_ptr<GeneratedBook>, SourceError>
  create(std::shared_ptr<SourceBudget> root, std::array<RasterImage, 2> images, bool text) {
    if (!root || (!text && (!images[0].valid() || !images[1].valid() || images[0].budget() != root || images[1].budget() != root))) {
      return std::unexpected(SourceError::INVALID_ARGUMENT);
    }

    // Includes this object, shared-owner bookkeeping and the fixed span/cursor
    // scratch used by a serialized worker callback. Literals allocate no storage.
    constexpr std::size_t OWNER_ALLOWANCE = 128;
    constexpr std::size_t SCRATCH_ALLOWANCE = sizeof(MixedTextSpan) + 256;
    auto credit = root->reserve({sizeof(GeneratedBook) + OWNER_ALLOWANCE + SCRATCH_ALLOWANCE, 0, 0, 0});

    if (!credit) {
      return std::unexpected(credit.error());
    }

    try {
      return std::shared_ptr<GeneratedBook>(new GeneratedBook(std::move(*credit), std::move(root),
                                                              std::move(images), text));
    } catch (const std::bad_alloc &) {
      return std::unexpected(SourceError::NO_MEMORY);
    }
  }

  std::shared_ptr<SourceBudget> budget() const noexcept override {
    return root_;
  }

  bool hasGlobalOrigin() const noexcept override {
    return true;
  }

  /** @param resource Exact namespace issued by the enclosing mixed source.
   * @return Typed destination for the introductory link and the Illustration button.
   */
  MixedAnchor firstIllustration(ModelResource resource) const noexcept {
    if (text_) {
      return {resource, REVISION, MixedTextPosition{{FIRST_IMAGE + 1, 1}, 0}};
    }

    return {resource, REVISION, MixedImagePosition{{FIRST_IMAGE + 1, 1}, 0}};
  }

  std::expected<MixedReadResult, SourceError> read(const MixedReadCommand &command, MixedSliceBuilder &out,
                                                   std::stop_token stop) override {
    if (stop.stop_requested()) {
      return std::unexpected(SourceError::CANCELLED);
    }

    if (command.revision.dataRevision != REVISION) {
      return std::unexpected(SourceError::REVISION_CHANGED);
    }

    if (!qualify(command.revision.source)) {
      return std::unexpected(SourceError::STALE_SOURCE);
    }

    if (!command.maxFragments || !command.maxTextBytes || !command.maxSpans) {
      return std::unexpected(SourceError::INVALID_ARGUMENT);
    }

    std::uint32_t block{};
    std::uint64_t offset{};

    if (command.start.kind == SourceAnchorKind::CURSOR) {
      const auto &cursor = command.start.cursor;

      if (cursor.source != command.revision.source || cursor.token[0] >> 32 != REVISION) {
        return std::unexpected(SourceError::INVALID_CURSOR);
      }

      block = static_cast<std::uint32_t>(cursor.token[0]);
      offset = cursor.token[1];
    } else if (command.start.kind != SourceAnchorKind::ENTRY) {
      return std::unexpected(SourceError::INVALID_CURSOR);
    }

    if (block > BLOCKS || (block == BLOCKS && offset != 0) || (block < BLOCKS && (isImage(block) ? offset != 0 : offset >= textFor(block).size()))) {
      return std::unexpected(SourceError::INVALID_CURSOR);
    }

    std::size_t fragments{};
    std::size_t copied{};
    std::size_t styled{};

    while (block < BLOCKS && fragments < command.maxFragments && out.remainingFragments()) {
      if (stop.stop_requested()) {
        return std::unexpected(SourceError::CANCELLED);
      }

      if (isImage(block)) {
        auto appended = out.image({block + 1, 1}, images_[block == FIRST_IMAGE ? 0 : 1]);

        if (!appended) {
          return std::unexpected(appended.error());
        }

        ++fragments;
        ++block;
        offset = 0;

        continue;
      }

      const auto text = textFor(block);
      const auto begin = static_cast<std::size_t>(offset);
      const auto count = std::min({text.size() - begin, CHUNK_BYTES, command.maxTextBytes - copied,
                                   out.remainingTextBytes()});

      if (!count) {
        break;
      }

      std::array<MixedTextSpan, 1> spans{};
      std::size_t spanCount{};

      if (block == 0 && begin < LINK.size()) {
        if (styled == command.maxSpans) {
          break;
        }

        CellStyle linkStyle;

        linkStyle.foreground = RgbColor{80, 190, 255};
        linkStyle.bold = true;
        linkStyle.underline = true;
        spans[0] = {0, std::min(count, LINK.size() - begin), linkStyle,
                    firstIllustration({command.revision.source, 1})};
        spanCount = 1;
      }

      const bool blockEnd = begin + count == text.size();
      auto appended = out.text({block + 1, 1}, offset, text.substr(begin, count), blockEnd,
                               std::span<const MixedTextSpan>(spans.data(), spanCount));

      if (!appended) {
        return std::unexpected(appended.error());
      }

      ++fragments;
      copied += count;
      styled += spanCount;
      offset += count;

      if (blockEnd) {
        ++block;
        offset = 0;
      }
    }

    return MixedReadResult{cursor(command.revision.source, block, offset),
                           block == BLOCKS ? SourceEdge::FINAL_END : SourceEdge::MORE};
  }

  std::expected<MixedAnchorResolution, SourceError> resolve(const MixedAnchor &anchor, std::uint64_t revision,
                                                            std::stop_token stop) override {
    if (stop.stop_requested()) {
      return std::unexpected(SourceError::CANCELLED);
    }

    if (revision != REVISION || anchor.revision != REVISION) {
      return std::unexpected(SourceError::REVISION_CHANGED);
    }

    if (anchor.resource.lineage != 1 || !qualify(anchor.resource.identity)) {
      return std::unexpected(SourceError::STALE_SOURCE);
    }

    const auto id = std::visit([](const auto &position) {
      return position.block;
    },
                               anchor.position);

    if (!id.value || id.value > BLOCKS || id.generation != 1) {
      return std::unexpected(SourceError::ROW_NOT_FOUND);
    }

    const auto block = static_cast<std::uint32_t>(id.value - 1);
    const bool valid = std::visit([&](const auto &position) {
      using Position = std::remove_cvref_t<decltype(position)>;

      if constexpr (std::is_same_v<Position, MixedImagePosition>) {
        return isImage(block) && position.fraction <= MixedImagePosition::IMAGE_END;
      } else {
        return !isImage(block) && position.byteOffset <= textFor(block).size();
      }
    },
                                  anchor.position);

    if (!valid) {
      return std::unexpected(SourceError::INVALID_CURSOR);
    }

    // The schema proves this logical block exists. Text replay always starts
    // at byte zero so the SDK can reconstruct decoder/grapheme/line state.
    return MixedAnchorResolution{anchor, cursor(anchor.resource.identity, block, 0)};
  }

private:
  static constexpr std::string_view LINK = "Visit the first illustration";
  static constexpr std::string_view INTRO =
    "Visit the first illustration\n"
    "This is one continuous document: paragraphs, styled links and two RGB illustrations. "
    "Use Up/Down or PageUp/PageDown to move, Home/End for document boundaries, F6 to select a link, "
    "and Enter to follow it. The buttons below return to the beginning or reveal the first picture.\n\n";
  static constexpr std::array<std::string_view, 3> PARAGRAPHS{
    "A paragraph is a logical block, not a screen row. Narrow the terminal and the words wrap again; "
    "the source still describes the same bytes. Paragraphs arrive in small pieces, so a viewport "
    "does not require a buffer containing the entire document.\n\n",
    "Text and pictures share one scrolling surface. An illustration occupies ordinary visual rows; "
    "moving by a single row can reveal just part of it. The immutable image owner remains alive "
    "while the current frame or a worker still needs its pixels.\n\n",
    "A link names a logical destination rather than a current row number. Reflow changes the rows, "
    "while the provider can still prove the destination's block and revision. This generated book "
    "has forty-eight logical blocks and only two predecoded illustrations.\n\n"};

  GeneratedBook(SourceCredit credit, std::shared_ptr<SourceBudget> root, std::array<RasterImage, 2> images,
                bool text) noexcept
      : credit_(std::move(credit)), root_(std::move(root)), images_(std::move(images)), text_(text) {
  }

  bool qualify(SourceStamp source) noexcept {
    if (!source.instance || !source.epoch) {
      return false;
    }

    if (!source_) {
      source_ = source;
    }

    return *source_ == source;
  }

  bool isImage(std::uint32_t block) const noexcept {
    return !text_ && (block == FIRST_IMAGE || block == SECOND_IMAGE);
  }

  static SourceCursor cursor(SourceStamp source, std::uint32_t block, std::uint64_t offset) noexcept {
    return {source, {(REVISION << 32) | block, offset}};
  }

  static std::string_view textFor(std::uint32_t block) noexcept {
    if (block == 0) {
      return INTRO;
    }

    if (block == FIRST_IMAGE || block == SECOND_IMAGE) {
      return "[Illustration placeholder: run without --text on a qualified SIXEL terminal to see RGB pixels.]\n\n";
    }

    return PARAGRAPHS[block % PARAGRAPHS.size()];
  }

  SourceCredit credit_;
  std::shared_ptr<SourceBudget> root_;
  std::array<RasterImage, 2> images_;
  std::optional<SourceStamp> source_;
  bool text_;
};

/** @param resources Shared-budget raster domain. @return Two predecoded procedural RGB24 owners or a typed failure. */
inline std::expected<std::array<RasterImage, 2>, RasterError> makeImages(const RasterContext &resources) {
  constexpr RasterExtent EXTENT{192, 128};
  std::array<RasterImage, 2> images;

  for (std::size_t picture = 0; picture < images.size(); ++picture) {
    auto buffer = resources.makeBuffer(EXTENT);

    if (!buffer) {
      return std::unexpected(buffer.error());
    }

    auto pixels = buffer->pixels();

    for (int y = 0; y < EXTENT.height; ++y) {
      for (int x = 0; x < EXTENT.width; ++x) {
        const auto offset = (static_cast<std::size_t>(y) * EXTENT.width + x) * 3;
        const bool stripe = ((x / 16 + y / 16) % 2) != 0;

        pixels[offset] = static_cast<std::uint8_t>(picture ? (stripe ? 240 : 35) : x * 255 / (EXTENT.width - 1));
        pixels[offset + 1] = static_cast<std::uint8_t>(y * 255 / (EXTENT.height - 1));
        pixels[offset + 2] = static_cast<std::uint8_t>(picture ? x * 255 / (EXTENT.width - 1) : (stripe ? 220 : 45));
      }
    }

    auto image = std::move(*buffer).seal();

    if (!image) {
      return std::unexpected(image.error());
    }

    images[picture] = std::move(*image);
  }

  return images;
}
} // namespace mixed_document_example

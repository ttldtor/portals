// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include "../src/widgets/mixed_document_projection.hpp"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string>
#include <thread>

namespace {
using namespace portals;
using namespace portals::detail;
int failures{};

void check(bool condition, const char *message) {
  if (!condition) {
    ++failures;
    std::cerr << message << '\n';
  }
}

struct BookBlock {
  RowId id;
  std::string text;
  RasterImage image;
  CellStyle style;
  std::optional<std::pair<std::size_t, std::size_t>> styled;
  MixedParagraphFormat format;
  std::optional<MixedParagraphStructure> structure;
  std::optional<RgbColor> transparentColor;
};

class Book final : public MixedDocumentProvider {
  // Declared before all backing storage so final credit release follows its destruction.
  SourceCredit credit_;
  SourceCredit textCredit_;
  std::shared_ptr<SourceBudget> root_;

public:
  explicit Book(std::shared_ptr<SourceBudget> root) : root_(std::move(root)) {
    auto reserved = root_->reserve({64 * 1024, 0, 0, 0});

    if (!reserved) {
      throw std::bad_alloc();
    }

    credit_ = std::move(*reserved);
    blocks.reserve(8);
  }

  void admitText(std::size_t bytes) {
    auto reserved = root_->reserve({bytes, 0, 0, 0});

    if (!reserved) {
      throw std::bad_alloc();
    }

    textCredit_ = std::move(*reserved);
  }

  std::shared_ptr<SourceBudget> budget() const noexcept override {
    return root_;
  }

  bool hasGlobalOrigin() const noexcept override {
    return origin;
  }

  bool remapsAnchors() const noexcept override {
    return remap;
  }

  std::expected<MixedReadResult, SourceError> read(const MixedReadCommand &command, MixedSliceBuilder &out,
                                                   std::stop_token stop) override {
    ++reads;

    if (stop.stop_requested()) {
      return std::unexpected(SourceError::CANCELLED);
    }

    if (command.revision.dataRevision != revision) {
      return std::unexpected(SourceError::REVISION_CHANGED);
    }

    auto index = command.start.kind == SourceAnchorKind::ENTRY ? std::uint64_t{} : command.start.cursor.token[0];
    auto offset = command.start.kind == SourceAnchorKind::ENTRY ? std::uint64_t{} : command.start.cursor.token[1];

    const bool rawCell = (index & (std::uint64_t{1} << 63)) != 0;

    index &= ~(std::uint64_t{1} << 63);

    if (cycle) {
      const auto selected = index == 1 ? std::uint64_t{1} : std::uint64_t{};
      const auto appended = out.text({selected + 1, 1}, 0, selected ? "b" : "a", true);

      if (!appended) {
        return std::unexpected(appended.error());
      }

      return MixedReadResult{{command.revision.source, {1 - selected, 0}}, SourceEdge::MORE};
    }

    if (index > blocks.size()) {
      return std::unexpected(SourceError::INVALID_CURSOR);
    }

    while (index < blocks.size() && out.remainingFragments()) {
      const auto &block = blocks[static_cast<std::size_t>(index)];

      if (rawCell && rawImage.valid()) {
        const auto appended = out.image(block.id, rawImage);

        if (!appended) {
          return std::unexpected(appended.error());
        }

        return MixedReadResult{{command.revision.source, {index + 1, 0}}, SourceEdge::FINAL_END};
      }

      if (block.image.valid()) {
        auto appended = out.image(block.id, block.image, block.transparentColor);

        if (!appended) {
          return std::unexpected(appended.error());
        }

        ++index;
        offset = 0;
        continue;
      }

      if (block.structure && block.structure->table && !rawCell) {
        const auto appended =
          out.structuredText(block.id, 0, {}, true, {}, block.style, block.format, &*block.structure);

        if (!appended) {
          return std::unexpected(appended.error());
        }

        ++index;
        offset = 0;
        continue;
      }

      if (offset > block.text.size()) {
        return std::unexpected(SourceError::INVALID_CURSOR);
      }

      const auto count =
        std::min({block.text.size() - static_cast<std::size_t>(offset), chunk, out.remainingTextBytes()});

      if (!count && offset != block.text.size()) {
        break;
      }

      const auto end = static_cast<std::size_t>(offset) + count;
      const auto finished = (end == block.text.size() && (!emptyEnd || !count)) || (rawCell && rawPrematureEnd);
      auto format = block.format;

      const auto *structure = !rawCell && block.structure ? &*block.structure : nullptr;

      if (rawCell && rawPolicyChange && offset) {
        format.spanPolicy = MixedSpanPolicy::CLUSTER_FIRST;
      }

      if (mismatchedEnd && !count) {
        format.alignment = MixedParagraphAlignment::RIGHT;
      }
      if (mismatchedBackgroundEnd && !count) {
        format.rowBackground = RgbColor{2, 4, 7};
      }
      std::array<MixedTextSpan, 1> spans{};
      std::span<const MixedTextSpan> selected;

      if (block.styled && block.styled->first < end && block.styled->second > offset) {
        spans[0].begin = std::max(block.styled->first, static_cast<std::size_t>(offset)) - offset;
        spans[0].end = std::min(block.styled->second, end) - offset;
        spans[0].style.bold = true;
        selected = spans;
      }

      auto id = block.id;

      if (rawCell && rawWrongBlock) {
        ++id.value;
      }

      auto appended = out.structuredText(id, offset, std::string_view(block.text).substr(offset, count), finished,
                                         selected, block.style, format, structure);

      if (!appended) {
        return std::unexpected(appended.error());
      }

      offset = end;

      if (finished) {
        ++index;
        offset = 0;
      }
    }

    return MixedReadResult{{command.revision.source, {rawCell ? index | (std::uint64_t{1} << 63) : index, offset}},
                           index == blocks.size() ? temporary ? SourceEdge::TEMPORARY_TAIL : SourceEdge::FINAL_END
                                                  : SourceEdge::MORE};
  }

  std::expected<MixedAnchorResolution, SourceError> resolve(const MixedAnchor &anchor, std::uint64_t revision,
                                                            std::stop_token) override {
    if (cycle) {
      return std::unexpected(SourceError::UNSUPPORTED);
    }
    if (revision != this->revision || (anchor.revision != revision && !remap)) {
      return std::unexpected(SourceError::REVISION_CHANGED);
    }

    const auto id = std::visit(
      [](const auto &value) {
        return value.block;
      },
      anchor.position);

    for (std::size_t index = 0; index != blocks.size(); ++index) {
      if (blocks[index].id == id) {
        MixedAnchorResolution result{anchor, {anchor.resource.identity, {index, 0}}};

        result.anchor.revision = revision;

        if (mappedPosition) {
          result.anchor.position = *mappedPosition;
        }

        if (contextEnabled && (!missingContext || *missingContext != index)) {
          const auto start = [&](std::size_t at) -> MixedAnchor {
            if (blocks[at].image.valid()) {
              return {anchor.resource, revision, MixedImagePosition{blocks[at].id, 0}};
            }

            return {anchor.resource, revision, MixedTextPosition{blocks[at].id, 0}};
          };

          result.context =
            MixedBlockContext{index ? std::optional(start(index - 1)) : std::nullopt, start(blocks.size() - 1)};

          if (wrongLast) {
            result.context->lastBlockStart = start(*wrongLast);
          }

          if (redirectedPredecessor && redirectedPredecessor->first == index) {
            result.context->previousBlockStart = start(redirectedPredecessor->second);
          }
        }

        return result;
      }
    }

    return std::unexpected(SourceError::ROW_NOT_FOUND);
  }

  std::vector<BookBlock> blocks;
  std::size_t chunk{7};
  std::uint64_t revision{1};
  bool remap{};
  std::optional<std::variant<MixedTextPosition, MixedImagePosition>> mappedPosition;
  bool origin{true};
  bool temporary{};
  bool cycle{};
  bool rawWrongBlock{};
  bool rawPrematureEnd{};
  bool rawPolicyChange{};
  RasterImage rawImage;
  bool emptyEnd{};
  bool mismatchedEnd{};
  bool mismatchedBackgroundEnd{};
  bool contextEnabled{};
  std::optional<std::size_t> missingContext;
  std::optional<std::size_t> wrongLast;
  std::optional<std::pair<std::size_t, std::size_t>> redirectedPredecessor;
  std::atomic<std::size_t> reads{};
};

class ManyFragments final : public MixedDocumentProvider {
  SourceCredit credit_;
  std::shared_ptr<SourceBudget> root_;

public:
  static constexpr std::uint64_t BLOCKS = 5000;

  explicit ManyFragments(std::shared_ptr<SourceBudget> root) : root_(std::move(root)) {
    auto credit = root_->reserve({4096, 0, 0, 0});

    if (!credit) {
      throw std::bad_alloc();
    }

    credit_ = std::move(*credit);
  }

  std::shared_ptr<SourceBudget> budget() const noexcept override {
    return root_;
  }

  bool hasGlobalOrigin() const noexcept override {
    return true;
  }

  std::expected<MixedReadResult, SourceError> read(const MixedReadCommand &command, MixedSliceBuilder &out,
                                                   std::stop_token stop) override {
    ++reads;
    observedFragments = command.maxFragments;

    auto next = command.start.kind == SourceAnchorKind::ENTRY ? std::uint64_t{} : command.start.cursor.token[0];

    while (next != BLOCKS && out.remainingFragments()) {
      if (stop.stop_requested()) {
        return std::unexpected(SourceError::CANCELLED);
      }

      const auto appended = out.text({next + 1, 1}, 0, {}, true);

      if (!appended) {
        return std::unexpected(appended.error());
      }

      ++next;
    }

    return MixedReadResult{{command.revision.source, {next, 0}},
                           next == BLOCKS ? SourceEdge::FINAL_END : SourceEdge::MORE};
  }

  std::atomic<std::size_t> reads{};
  std::atomic<std::size_t> observedFragments{};
};

struct Fixture {
  std::shared_ptr<SourceBudget> root;
  std::shared_ptr<Book> book;
  std::shared_ptr<MixedDocumentSource> source;
  std::optional<RasterContext> raster;

  Fixture() {
    root = *SourceBudget::create({.maxBytes = 32 * 1024 * 1024, .maxPages = 16, .maxWork = 4, .maxConsumers = 8});
    book = std::make_shared<Book>(root);

    RasterOptions options;

    options.budget = root;
    raster = std::move(*RasterContext::create(options));
  }

  void mount() {
    MixedDocumentOptions options;

    options.pageBytes = 16 * 1024;
    options.maxFragments = 2;
    options.maxTextBytes = 14;
    options.maxSpans = 4;
    source = *MixedDocumentSource::create(book, root, options);
  }

  RasterImage image(std::int32_t width, std::int32_t height) {
    auto buffer = raster->makeBuffer({width, height});

    if (!buffer) {
      throw std::bad_alloc();
    }

    std::ranges::fill(buffer->pixels(), std::uint8_t{100});

    return *std::move(*buffer).seal();
  }

  MixedProjectionIntent intent(CellSize viewport) {
    MixedProjectionIntent result;

    result.request = *source->begin(book->revision);
    result.viewport = viewport;
    result.geometry = {{1, 1}, 1, RasterGeometryProvenance::EXPLICIT_OVERRIDE, raster->domainId()};

    return result;
  }
};

struct ProjectionResult {
  std::expected<std::shared_ptr<const MixedProjectionFrame>, SourceError> frame =
    std::unexpected(SourceError::NO_PROGRESS);
  std::size_t more{};
};

ProjectionResult project(const std::shared_ptr<MixedProjectionWork> &work, std::size_t maxSteps = 20000) {
  ProjectionResult result;
  std::thread worker([&] {
    for (std::size_t index = 0; index != maxSteps; ++index) {
      auto next = work->advance();

      if (!next) {
        result.frame = std::unexpected(next.error());
        return;
      }

      if (next->state == MixedProjectionState::READY) {
        result.frame = next->frame;
        return;
      }

      ++result.more;
    }
  });

  worker.join();

  return result;
}

ProjectionResult project(Fixture &fixture, MixedProjectionIntent intent, MixedProjectionConfig config = {}) {
  auto work = MixedProjectionWork::create(fixture.source, intent, config);

  if (!work) {
    return {std::unexpected(work.error()), 0};
  }

  return project(*work);
}

void flowAndRowNavigation() {
  Fixture fixture;

  fixture.book->blocks.push_back({{1, 1}, "alpha bravo"});
  fixture.book->blocks.push_back({{2, 1}, {}, fixture.image(4, 3)});
  fixture.book->blocks[1].transparentColor = RgbColor{40, 44, 52};
  fixture.book->blocks.push_back({{3, 1}, "omega"});
  fixture.book->blocks.push_back({{4, 1}, {}, fixture.image(4, 2)});
  fixture.mount();

  auto first = project(fixture, fixture.intent({4, 7}));

  check(first.frame && (*first.frame)->rows.size() == 7, "mixed projection failed paragraph/image/paragraph flow");

  if (!first.frame) {
    return;
  }

  const auto &rows = (*first.frame)->rows;
  check(std::get<MixedProjectionImageRow>(rows[3]).transparent_color == std::optional<RgbColor>{RgbColor{40, 44, 52}},
        "source color key survives projection into each image row");

  check(std::get<MixedProjectionTextRow>(rows[0]).text.bytes() == "alph" &&
          std::get<MixedProjectionTextRow>(rows[2]).text.bytes() == "avo" &&
          std::get<MixedProjectionImageRow>(rows[3]).rowWithinImage == 0 &&
          std::get<MixedProjectionImageRow>(rows[5]).rowWithinImage == 2 &&
          std::get<MixedProjectionTextRow>(rows[6]).text.bytes() == "omeg",
        "hard wrap or image cell rows are inconsistent");
  check(!std::get<MixedProjectionTextRow>(rows[0]).runs.empty(), "base text was omitted from paint runs");

  auto downIntent = fixture.intent({4, 3});

  downIntent.absoluteTopRow = 4;

  auto down = project(fixture, downIntent);

  check(down.frame && std::get<MixedProjectionImageRow>((*down.frame)->rows.front()).rowWithinImage == 1,
        "one row movement flipped the whole image");

  if (!down.frame) {
    return;
  }

  auto upIntent = fixture.intent({4, 3});

  upIntent.anchor = (*down.frame)->firstAnchor;
  upIntent.rowDelta = -1;

  auto up = project(fixture, upIntent);

  check(up.frame && std::get<MixedProjectionImageRow>((*up.frame)->rows.front()).rowWithinImage == 0,
        "image anchor replay failed one-row upward navigation");

  auto tailIntent = fixture.intent({4, 3});

  tailIntent.tail = true;

  auto tail = project(fixture, tailIntent);

  check(tail.frame && (*tail.frame)->finalEnd && (*tail.frame)->rows.size() == 3 &&
          std::get<MixedProjectionImageRow>((*tail.frame)->rows.back()).block == RowId{4, 1},
        "tail projection did not retain a bounded final viewport");
}

void simultaneousImagesSurviveSourceReplacement() {
  Fixture fixture;

  fixture.book->blocks.push_back({{1, 1}, "alpha bravo"});
  fixture.book->blocks.push_back({{2, 1}, {}, fixture.image(4, 3)});
  fixture.book->blocks.push_back({{3, 1}, "omega"});
  fixture.book->blocks.push_back({{4, 1}, {}, fixture.image(4, 2)});
  fixture.mount();

  auto illustrated = project(fixture, fixture.intent({4, 10}));

  check(illustrated.frame && (*illustrated.frame)->rows.size() == 10,
        "one viewport did not include both distinct image blocks");

  if (!illustrated.frame || (*illustrated.frame)->rows.size() != 10) {
    return;
  }

  const auto oldResource = (*illustrated.frame)->intent.request.resource;
  std::weak_ptr<MixedDocumentSource> oldSource = fixture.source;
  std::weak_ptr<Book> oldProvider = fixture.book;

  fixture.source.reset();
  fixture.book.reset();

  check(oldSource.expired() && oldProvider.expired(), "a published projection retained its source or provider");

  fixture.book = std::make_shared<Book>(fixture.root);
  fixture.book->blocks.push_back({{1, 1}, "text only"});
  fixture.mount();

  auto replacement = project(fixture, fixture.intent({4, 3}));

  check(replacement.frame && (*replacement.frame)->intent.request.resource != oldResource &&
          std::ranges::none_of((*replacement.frame)->rows,
                               [](const auto &row) {
                                 return std::holds_alternative<MixedProjectionImageRow>(row);
                               }),
        "text-only replacement inherited old source identity or image rows");

  fixture.raster->close();

  {
    const auto &rows = (*illustrated.frame)->rows;
    const auto *first = std::get_if<MixedProjectionImageRow>(&rows[3]);
    const auto *second = std::get_if<MixedProjectionImageRow>(&rows[8]);

    check(first && second && first->block == RowId{2, 1} && second->block == RowId{4, 1} &&
            first->image.id() != second->image.id() && first->image.extent() == RasterExtent{4, 3} &&
            second->image.extent() == RasterExtent{4, 2} && first->image.pixels().size() == 36 &&
            second->image.pixels().size() == 24 &&
            std::ranges::all_of(first->image.pixels(),
                                [](auto value) {
                                  return value == 100;
                                }) &&
            std::ranges::all_of(second->image.pixels(),
                                [](auto value) {
                                  return value == 100;
                                }) &&
            fixture.raster->usage().resources == 2 && fixture.raster->usage().resident_bytes == 60,
          "two visible image blocks lost full pixel owners after source destruction and raster closure");
  }

  illustrated.frame->reset();

  check(fixture.raster->usage().resources == 0 && fixture.raster->usage().resident_bytes == 0 && replacement.frame &&
          std::get<MixedProjectionTextRow>((*replacement.frame)->rows.front()).text.bytes() == "text",
        "retiring the illustrated frame retained images or damaged its text-only replacement");

  if (replacement.frame) {
    replacement.frame->reset();
  }
  fixture.source.reset();
  fixture.book.reset();
  fixture.raster.reset();

  check(fixture.root->usage().bytes == SourceBudget::ROOT_METADATA_BYTES,
        "retired projections and sources retained aggregate resource charges");
}

void splitUtf8AndLongParagraph() {
  Fixture fixture;

  fixture.book->chunk = 1;
  fixture.book->blocks.push_back({{1, 1}, "e\xCC\x81x\xF0\x9F\x99\x82z"});
  fixture.mount();

  auto result = project(fixture, fixture.intent({5, 1}));

  check(result.frame && (*result.frame)->rows.size() == 1 &&
          std::get<MixedProjectionTextRow>((*result.frame)->rows[0]).text.graphemes().size() == 4 &&
          std::get<MixedProjectionTextRow>((*result.frame)->rows[0]).text.measure() == 5,
        "source-page seams split a scalar or extended grapheme");

  Fixture longBook;

  longBook.book->blocks.push_back({{1, 1}, std::string(10000, 'a')});
  longBook.mount();

  MixedProjectionConfig config;

  config.maxClusterBytes = 16;
  config.maxFrameBytes = 1024;
  config.workBytes = 512;

  auto intent = longBook.intent({17, 3});
  auto work = MixedProjectionWork::create(longBook.source, intent, config);

  check(work.has_value(), "bounded long-paragraph projection admission failed");

  if (!work) {
    return;
  }

  const auto wrongThread = (*work)->advance();

  check(!wrongThread && wrongThread.error() == SourceError::WRONG_THREAD, "UI projection executed worker-only layout");

  auto longResult = project(*work);

  if (!longResult.frame || !longResult.more || longBook.book->reads >= 100) {
    std::cerr << "long paragraph: error=" << (longResult.frame ? -1 : static_cast<int>(longResult.frame.error()))
              << " more=" << longResult.more << " reads=" << longBook.book->reads.load() << '\n';
  }

  check(longResult.frame && longResult.more > 0 && (*longResult.frame)->rows.size() == 3 &&
          std::get<MixedProjectionTextRow>((*longResult.frame)->rows.back()).end == 51 && longBook.book->reads < 100,
        "long paragraph was fully materialized, truncated or not split into work quanta");
}

void stylesControlsAndFailures() {
  Fixture fixture;

  fixture.book->chunk = 1;
  fixture.book->blocks.push_back({{1, 1},
                                  "ab\x1B"
                                  "cd",
                                  {},
                                  {},
                                  {{0, 2}}});
  fixture.mount();

  auto result = project(fixture, fixture.intent({20, 2}));

  check(result.frame && std::get<MixedProjectionTextRow>((*result.frame)->rows[0]).text.bytes() == "ab\\u001Bcd" &&
          std::get<MixedProjectionTextRow>((*result.frame)->rows[0]).runs.front().style.bold &&
          !std::get<MixedProjectionTextRow>((*result.frame)->rows[0]).runs.back().style.bold,
        "style leaked beyond its span or terminal control was emitted raw");

  Fixture malformed;

  malformed.book->blocks.push_back({{1, 1}, "e\xCC\x81", {}, {}, {{0, 1}}});
  malformed.mount();

  auto rejected = project(malformed, malformed.intent({4, 2}));

  check(!rejected.frame && rejected.frame.error() == SourceError::INVALID_REPLY,
        "style endpoint inside an extended grapheme was silently accepted");

  Fixture partial;

  partial.book->blocks.push_back({{1, 1}, "\xF0\x9F"});
  partial.mount();

  auto invalidUtf8 = project(partial, partial.intent({4, 2}));

  check(!invalidUtf8.frame && invalidUtf8.frame.error() == SourceError::INVALID_REPLY,
        "truncated UTF-8 published a partial frame");
}

void anchorsGeometryAndCredits() {
  Fixture fixture;

  fixture.book->blocks.push_back({{1, 1}, "abcdefghij"});
  fixture.book->blocks.push_back({{2, 1}, {}, fixture.image(2, 5)});
  fixture.mount();

  auto intent = fixture.intent({4, 2});

  intent.absoluteTopRow = 1;

  auto first = project(fixture, intent);

  check(first.frame && (*first.frame)->firstAnchor, "source anchor was not retained");

  if (!first.frame || !(*first.frame)->firstAnchor) {
    return;
  }

  auto resized = fixture.intent({3, 2});

  resized.anchor = (*first.frame)->firstAnchor;

  auto reflow = project(fixture, resized);

  check(reflow.frame && std::get<MixedProjectionTextRow>((*reflow.frame)->rows.front()).begin == 3,
        "reflow did not preserve the containing logical text position");

  auto reveal = fixture.intent({4, 2});
  const MixedAnchor mark{fixture.source->resource(), 1, MixedImagePosition{{2, 1}, 0}};

  reveal.request = *fixture.source->begin(1, {}, mark);

  auto revealed = project(fixture, reveal);

  check(revealed.frame && std::get<MixedProjectionImageRow>((*revealed.frame)->rows.front()).block == RowId{2, 1},
        "provider-proven image reveal did not finish");

  auto foreign = fixture.intent({4, 2});

  foreign.geometry.resource_domain += 1;
  foreign.absoluteTopRow = 3;

  auto domainFailure = project(fixture, foreign);

  check(!domainFailure.frame && domainFailure.frame.error() == SourceError::UNSUPPORTED,
        "foreign raster domain reached visible publication");

  const auto before = fixture.root->usage().bytes;
  auto blocker = fixture.root->reserve({fixture.root->options().maxBytes - before, 0, 0, 0});
  auto denied = MixedProjectionWork::create(fixture.source, fixture.intent({4, 2}));

  check(blocker && !denied && denied.error() == SourceError::WOULD_BLOCK &&
          std::get<MixedProjectionTextRow>((*first.frame)->rows.front()).text.bytes() == "efgh",
        "failed next projection damaged an independently pinned last-good frame");
}

void remappedTextImageReveals() {
  MixedProjectionConfig config;

  // Keep the fixture image at its natural eight-row height, independent of the viewport width.
  config.imageUpscale = false;

  for (const bool toImage : {false, true}) {
    for (const bool withContext : {false, true}) {
      for (const std::uint64_t revision : {1, 2}) {
        Fixture fixture;

        fixture.book->remap = true;
        fixture.book->revision = revision;
        fixture.book->contextEnabled = withContext;
        fixture.book->blocks.push_back(toImage ? BookBlock{{1, 1}, {}, fixture.image(4, 8)}
                                               : BookBlock{{1, 1}, "first\nsecond\nthird\nfourth\nfifth"});
        fixture.book->mappedPosition =
          toImage ? std::variant<MixedTextPosition, MixedImagePosition>(
                      MixedImagePosition{{1, 1}, MixedImagePosition::IMAGE_END / 2})
                  : std::variant<MixedTextPosition, MixedImagePosition>(MixedTextPosition{{1, 1}, 6});
        fixture.mount();

        const auto original = toImage ? MixedAnchor{fixture.source->resource(), 1, MixedTextPosition{{1, 1}, 17}}
                                      : MixedAnchor{fixture.source->resource(), 1, MixedImagePosition{{1, 1}, 12345}};
        auto intent = fixture.intent({12, 2});

        intent.request = *fixture.source->begin(revision, {}, original);

        const auto result = project(fixture, intent, config);

        check(result.frame.has_value(), "explicit text/image remapping failed to reach a projection frame");

        if (!result.frame) {
          continue;
        }

        const auto &frame = **result.frame;

        check(frame.intent.request.reveal == original,
              "text/image projection replaced the requested logical mark with its mapped position");
        check(frame.firstAnchor && frame.firstAnchor->resource == original.resource &&
                frame.firstAnchor->revision == revision &&
                std::holds_alternative<MixedImagePosition>(frame.firstAnchor->position) == toImage,
              "text/image projection retained the stale anchor kind or revision");
        check(!frame.rows.empty(), "text/image remapping produced an empty projection frame");

        if (frame.rows.empty()) {
          continue;
        }

        if (toImage) {
          const auto *row = std::get_if<MixedProjectionImageRow>(&frame.rows.front());

          check(row && row->block == RowId{1, 1} && row->totalRows == 8 && row->destination.width == 4 &&
                  row->destination.height == 8 && row->rowWithinImage == 4,
                "text-to-image reveal lost the mapped image fraction");
        } else {
          const auto *row = std::get_if<MixedProjectionTextRow>(&frame.rows.front());

          check(row && row->block == RowId{1, 1} && row->begin == 6 && row->text.bytes() == "second",
                "image-to-text reveal lost the mapped source byte offset");
        }
      }
    }
  }
}

void remappedTextPositionStillRequiresExistingBytes() {
  Fixture fixture;

  fixture.book->remap = true;
  fixture.book->blocks.push_back({{1, 1}, "abc"});
  fixture.book->mappedPosition = MixedTextPosition{{1, 1}, 100};
  fixture.mount();

  const MixedAnchor original{fixture.source->resource(), 1, MixedImagePosition{{1, 1}, 0}};
  auto intent = fixture.intent({12, 2});

  intent.request = *fixture.source->begin(1, {}, original);

  const auto result = project(fixture, intent);

  check(!result.frame && result.frame.error() == SourceError::ROW_NOT_FOUND,
        "image-to-text remapping published an unproven byte offset beyond the target block");
}

void temporaryTailAndUnknownOrigin() {
  Fixture fixture;

  fixture.book->temporary = true;
  fixture.book->blocks.push_back({{1, 1}, "short"});
  fixture.mount();

  auto available = project(fixture, fixture.intent({8, 3}));

  check(available.frame && !(*available.frame)->finalEnd && available.more < 10,
        "temporary tail busy-looped rather than exposing bounded available content");

  Fixture unknown;

  unknown.book->origin = false;
  unknown.book->blocks.push_back({{1, 1}, "abc"});
  unknown.mount();

  auto absolute = unknown.intent({4, 2});

  absolute.absoluteTopRow = 0;

  auto rejected = MixedProjectionWork::create(unknown.source, absolute);

  check(!rejected && rejected.error() == SourceError::UNSUPPORTED, "ENTRY was silently treated as a global origin");

  Fixture cycling;

  cycling.book->cycle = true;
  cycling.mount();

  auto cyclicIntent = cycling.intent({4, 2});

  cyclicIntent.tail = true;

  auto cyclic = project(cycling, cyclicIntent);

  if (cyclic.frame || cyclic.frame.error() != SourceError::CURSOR_CYCLE) {
    std::cerr << "cursor cycle: error=" << (cyclic.frame ? -1 : static_cast<int>(cyclic.frame.error()))
              << " more=" << cyclic.more << " reads=" << cycling.book->reads.load() << '\n';
  }

  check(!cyclic.frame && cyclic.frame.error() == SourceError::CURSOR_CYCLE && cycling.book->reads < 10,
        "cyclic source cursors repeated indefinitely during tail navigation");
}

void impossibleWorkOverlap() {
  auto root = *SourceBudget::create({.maxBytes = 32 * 1024 * 1024, .maxPages = 2, .maxWork = 1});
  auto book = std::make_shared<Book>(root);

  book->blocks.push_back({{1, 1}, "text"});

  auto source = *MixedDocumentSource::create(book, root);
  MixedProjectionIntent intent;

  intent.request = *source->begin(1);
  intent.viewport = {4, 2};

  const auto before = root->usage();
  auto rejected = MixedProjectionWork::create(source, intent);
  const auto after = root->usage();

  check(!rejected && rejected.error() == SourceError::PAGE_TOO_LARGE && before.bytes == after.bytes && !after.work &&
          !book->reads,
        "impossible scanner/source work overlap was admitted as permanent backpressure");
}

void crlfBoundariesAcrossQuanta() {
  Fixture fixture;

  fixture.book->chunk = 1;
  fixture.book->blocks.push_back({{1, 1}, "a\r\nb"});
  fixture.mount();

  MixedProjectionConfig config;

  config.workBytes = 512;
  config.maxClusterBytes = 16;
  config.maxFrameBytes = 1024;

  auto normal = project(fixture, fixture.intent({8, 2}), config);

  check(normal.frame && normal.more && (*normal.frame)->rows.size() == 2 &&
          std::get<MixedProjectionTextRow>((*normal.frame)->rows[0]).text.bytes() == "a" &&
          std::get<MixedProjectionTextRow>((*normal.frame)->rows[0]).begin == 0 &&
          std::get<MixedProjectionTextRow>((*normal.frame)->rows[0]).end == 3 &&
          std::get<MixedProjectionTextRow>((*normal.frame)->rows[1]).begin == 3,
        "split CRLF did not remain one newline with original source anchors");

  auto locate = [&](std::uint64_t offset) {
    auto intent = fixture.intent({8, 1});

    intent.anchor = MixedAnchor{fixture.source->resource(), 1, MixedTextPosition{{1, 1}, offset}};

    return project(fixture, intent, config);
  };

  auto start = locate(1);
  auto midpoint = locate(2);
  auto after = locate(3);

  check(start.frame && std::get<MixedProjectionTextRow>((*start.frame)->rows[0]).begin == 0 && !midpoint.frame &&
          midpoint.frame.error() == SourceError::INVALID_CURSOR && after.frame &&
          std::get<MixedProjectionTextRow>((*after.frame)->rows[0]).begin == 3,
        "CRLF midpoint anchor was accepted or valid surrounding anchors were rejected");

  Fixture styled;

  styled.book->chunk = 1;
  styled.book->blocks.push_back({{1, 1}, "a\r\nb", {}, {}, {{0, 2}}});
  styled.mount();

  auto rejected = project(styled, styled.intent({8, 1}), config);

  check(!rejected.frame && rejected.frame.error() == SourceError::INVALID_REPLY,
        "a visible row committed before rejecting a split-page CRLF style boundary");

  Fixture continuous;

  continuous.book->chunk = 1;
  continuous.book->blocks.push_back({{1, 1}, "a\r\nb", {}, {}, {{1, 3}}});
  continuous.mount();

  auto valid = project(continuous, continuous.intent({8, 2}), config);

  check(valid.frame && (*valid.frame)->rows.size() == 2,
        "a style covering the complete CRLF pair was rejected at an arbitrary fragment seam");

  Fixture lone;

  lone.book->chunk = 1;
  lone.book->blocks.push_back({{1, 1}, "a\rb\r"});
  lone.mount();

  auto bare = project(lone, lone.intent({8, 3}), config);

  check(bare.frame && (*bare.frame)->finalEnd && (*bare.frame)->rows.size() == 2 &&
          std::get<MixedProjectionTextRow>((*bare.frame)->rows[0]).end == 2 &&
          std::get<MixedProjectionTextRow>((*bare.frame)->rows[1]).begin == 2 &&
          std::get<MixedProjectionTextRow>((*bare.frame)->rows[1]).end == 4,
        "deferred bare CR lost its following scalar or definitive block-end row");
}

void quadraticSourceValidationAdmission() {
  auto root = *SourceBudget::create({.maxBytes = 32 * 1024 * 1024, .maxPages = 4, .maxWork = 4});
  auto provider = std::make_shared<ManyFragments>(root);
  MixedDocumentOptions options;

  options.pageBytes = 2 * 1024 * 1024;
  options.maxFragments = 4096;
  options.maxTextBytes = 1024 * 1024;
  options.maxSpans = 4096;

  auto source = *MixedDocumentSource::create(provider, root, options);
  MixedProjectionConfig config;

  config.workBytes = 1024 * 1024;
  config.maxFrameCells = 64;
  config.maxFrameBytes = 1024;
  config.maxClusterBytes = 16;

  MixedProjectionIntent intent;

  intent.request = *source->begin(1);
  intent.viewport = {4, 4};
  intent.tail = true;

  const auto caps = mixedProjectionReadLimits(config);
  const auto triangular = caps.maxFragments * (caps.maxFragments - 1) / 2;
  const auto readWork = 1 + caps.maxTextBytes + caps.maxFragments * sizeof(MixedFragment) +
                        caps.maxSpans * sizeof(MixedTextSpan) + triangular;
  auto work = MixedProjectionWork::create(source, intent, config);

  check(work && caps.maxFragments > 64 && triangular <= config.workBytes / 16,
        "many-fragment read cap did not bound quadratic source continuity validation");

  if (!work) {
    return;
  }

  std::expected<MixedProjectionStep, SourceError> first = std::unexpected(SourceError::NO_PROGRESS);
  std::thread worker([&] {
    first = (*work)->advance();
  });

  worker.join();

  check(first && first->state == MixedProjectionState::MORE && provider->reads > 0 &&
          provider->observedFragments == caps.maxFragments && provider->reads * readWork <= config.workBytes,
        "a source load ran without prepaying its worst-case continuity scan in the quantum");

  auto complete = project(*work);

  check(complete.frame && (*complete.frame)->finalEnd && (*complete.frame)->rows.size() == 4 &&
          std::get<MixedProjectionTextRow>((*complete.frame)->rows.back()).block.value == ManyFragments::BLOCKS,
        "bounded many-fragment validation failed to reach the final independently readable viewport");
}

void deferredCrAtExactQuantumBoundary() {
  for (const auto suffix : {std::string_view("\r\n"), std::string_view("\rz")}) {
    Fixture fixture;

    fixture.book->blocks.push_back({{1, 1}, std::string(255, 'a') + std::string(suffix)});
    fixture.mount();

    MixedProjectionConfig config;

    config.workBytes = 512;
    config.maxClusterBytes = 16;
    config.maxFrameBytes = 1024;

    // The line costs exactly512 units (1 +2*255 bytes +1 run), before CR validation.
    auto work = MixedProjectionWork::create(fixture.source, fixture.intent({255, 1}), config);

    check(work.has_value(), "exact-quantum CR fixture admission failed");

    if (!work) {
      continue;
    }

    auto result = project(*work, 256);
    const auto end = suffix == "\r\n" ? std::uint64_t{257} : std::uint64_t{256};

    check(result.frame && result.more > 0 && result.more < 256 &&
            std::get<MixedProjectionTextRow>((*result.frame)->rows.front()).text.bytes().size() == 255 &&
            std::get<MixedProjectionTextRow>((*result.frame)->rows.front()).end == end,
          "deferred CR validation retried forever before an exact-quantum row");
  }
}

std::vector<std::string> textRows(const ProjectionResult &result) {
  std::vector<std::string> rows;

  if (result.frame) {
    for (const auto &row : (*result.frame)->rows) {
      if (const auto *text = std::get_if<MixedProjectionTextRow>(&row)) {
        rows.emplace_back(text->text.bytes());
      }
    }
  }

  return rows;
}

void wordParagraphsAndOriginalPositions() {
  Fixture fixture;
  MixedParagraphFormat format;

  format.wrap = MixedParagraphWrap::WORD;
  fixture.book->chunk = 1;
  fixture.book->blocks.push_back({{1, 1}, "  one  two three   four  ", {}, {}, {}, format});
  fixture.mount();

  auto result = project(fixture, fixture.intent({9, 8}));

  check(textRows(result) == std::vector<std::string>{"one  two", "three", "four"},
        "WORD did not preserve interior spaces, trim edges and wrap at whole words");

  if (!result.frame || (*result.frame)->rows.size() != 3) {
    return;
  }

  const auto &second = std::get<MixedProjectionTextRow>((*result.frame)->rows[1]);

  check(second.begin == 11 && !second.sourceRuns.empty() && second.sourceRuns.front().sourceBegin == 11,
        "word-tail reflow invented an offset instead of preserving the original byte domain");

  auto reveal = fixture.intent({6, 2});

  reveal.anchor = MixedAnchor{fixture.source->resource(), 1, MixedTextPosition{{1, 1}, 11}};

  auto relocated = project(fixture, reveal);

  check(relocated.frame && std::get<MixedProjectionTextRow>((*relocated.frame)->rows.front()).text.bytes() == "three",
        "word anchor did not reflow to the original source cluster");

  Fixture longWord;

  longWord.book->blocks.push_back({{1, 1}, std::string(10000, 'x'), {}, {}, {}, format});
  longWord.mount();

  MixedProjectionConfig config;

  config.workBytes = 512;
  config.maxClusterBytes = 16;
  config.maxFrameBytes = 128;

  auto bounded = project(longWord, longWord.intent({8, 2}), config);

  check(textRows(bounded) == std::vector<std::string>{"xxxxxxxx", "xxxxxxxx"} && bounded.more > 0 &&
          longWord.book->reads < 20,
        "long WORD waited for the word end or exhausted its bounded fallback");

  Fixture ending;

  ending.book->blocks.push_back({{1, 1}, "last\n", {}, {}, {}, format});
  ending.mount();

  auto eof = ending.intent({8, 2});

  eof.anchor = MixedAnchor{ending.source->resource(), 1, MixedTextPosition{{1, 1}, 5}};

  auto last = project(ending, eof);

  check(textRows(last) == std::vector<std::string>{"last"},
        "WORD EOF after LF did not resolve to the final content row");
}

void ordinarySourcePageCapacityRemainsCompact() {
  Fixture fixture;
  MixedDocumentOptions options;

  options.pageBytes = 16 * 1024;
  options.maxFragments = 8;
  options.maxTextBytes = 14;
  options.maxSpans = 4;

  auto compact = MixedDocumentSource::create(fixture.book, fixture.root, options);
  auto defaults = MixedDocumentSource::create(fixture.book, fixture.root);

  check(compact.has_value(), "optional structures enlarged every ordinary fragment beyond compact source pages");
  check(defaults.has_value(), "structural hints invalidated default source page capacities");
}

void tableRowsStreamCellsWithOriginalOffsets() {
  Fixture fixture;
  MixedParagraphFormat format;
  MixedParagraphStructure structure;

  format.wrap = MixedParagraphWrap::WORD;
  structure.table.emplace();
  structure.table->sourceBytes = 22;
  structure.table->totalColumns = 3;
  structure.table->cellCount = 3;
  structure.table->cells[0].begin = 0;
  structure.table->cells[0].end = 13;
  structure.table->cells[1].begin = 16;
  structure.table->cells[1].end = 18;
  structure.table->cells[1].alignment = MixedParagraphAlignment::RIGHT;
  structure.table->cells[2].begin = 21;
  structure.table->cells[2].end = 22;
  structure.table->cells[2].alignment = MixedParagraphAlignment::CENTER;
  fixture.book->chunk = 1;
  fixture.book->blocks.push_back({{1, 1}, "one two three | 42 | x", {}, {}, {}, format, structure});
  fixture.mount();

  auto &table = *fixture.book->blocks[0].structure->table;

  table.sourceBytes = fixture.book->blocks[0].text.size();
  table.cells[0].end = 13;
  table.cells[1].begin = 16;
  table.cells[1].end = 18;
  table.cells[2].begin = 21;
  table.cells[2].end = 22;

  for (auto &cell : table.cells) {
    cell.start = {fixture.source->resource().identity, {std::uint64_t{1} << 63, cell.begin}};
  }

  table.nextRowCursor = {fixture.source->resource().identity, {1, 0}};
  table.edgeAfter = SourceEdge::FINAL_END;

  auto result = project(fixture, fixture.intent({22, 8}));

  check(result.frame && (*result.frame)->rows.size() == 3, "table cells did not wrap independently in one visual row");

  if (result.frame && !(*result.frame)->rows.empty()) {
    const auto &row = std::get<MixedProjectionTextRow>((*result.frame)->rows.front());

    check(row.runs.size() >= 3 && row.runs[1].column == 12 && row.runs[2].column == 18,
          "table authored cell alignment or column geometry was lost");
    check(row.sourceRuns.size() >= 3 && row.sourceRuns.back().sourceBegin == 21,
          "composed table maps changed canonical row byte coordinates");
  }
}

void tableAfterSpacingKeepsSemanticEnd() {
  Fixture fixture;
  MixedParagraphStructure structure;
  structure.table.emplace();
  structure.table->totalColumns = structure.table->cellCount = 1;
  structure.table->sourceBytes = 3;
  structure.table->cells[0].end = 3;
  MixedParagraphFormat lastFormat;
  lastFormat.spaceAfter = 1;
  fixture.book->blocks.push_back({{1, 1}, "one", {}, {}, {}, {}, structure});
  fixture.book->blocks.push_back({{2, 1}, "two", {}, {}, {}, lastFormat, structure});
  fixture.book->blocks.push_back({{3, 1}, "prose", {}, {}, {}, {}, {}});
  fixture.mount();

  for (std::size_t i = 0; i < 2; ++i) {
    auto &table = *fixture.book->blocks[i].structure->table;
    table.cells[0].start = {fixture.source->resource().identity, {(std::uint64_t{1} << 63) | i, 0}};
    table.nextRowCursor = {fixture.source->resource().identity, {i + 1, 0}};
    table.edgeAfter = SourceEdge::MORE;
  }

  const auto result = project(fixture, fixture.intent({16, 8}));
  check(textRows(result) == std::vector<std::string>{"one", "two", "", "prose"},
        "table after-spacing lost or inserted between rows");
  auto intent = fixture.intent({16, 1});
  intent.anchor = MixedAnchor{fixture.source->resource(), 1, MixedTextPosition{{2, 1}, 3}};
  const auto end = project(fixture, intent);
  check(textRows(end) == std::vector<std::string>{"two"}, "table semantic end resolved to spacer");

  auto spacerIntent = fixture.intent({16, 1});
  spacerIntent.absoluteTopRow = 2;
  const auto spacer = project(fixture, spacerIntent);
  check(spacer.frame && textRows(spacer) == std::vector<std::string>{""} && (*spacer.frame)->firstAnchor &&
          (*spacer.frame)->rowOrigins.size() == 1 &&
          std::holds_alternative<MixedTextPosition>((*spacer.frame)->rowOrigins.front().blockStart.position) &&
          std::get<MixedTextPosition>((*spacer.frame)->rowOrigins.front().blockStart.position).block == RowId{2, 1} &&
          (*spacer.frame)->rowOrigins.front().rowWithinBlock == 1,
        "table spacer lost its physical origin");
  if (spacer.frame && (*spacer.frame)->firstAnchor && (*spacer.frame)->rowOrigins.size() == 1) {
    auto nextIntent = fixture.intent({16, 1});
    nextIntent.anchor = (*spacer.frame)->firstAnchor;
    nextIntent.origin = (*spacer.frame)->rowOrigins.front();
    nextIntent.rowDelta = 1;
    check(textRows(project(fixture, nextIntent)) == std::vector<std::string>{"prose"},
          "relative scroll from table spacer did not reach following prose");
  }
}

void tableWordBoundaryResumesAfterFullCellRow() {
  for (const auto chunk : {std::size_t{1}, std::size_t{64}}) {
    Fixture fixture;
    MixedParagraphFormat format;
    MixedParagraphStructure structure;

    format.wrap = MixedParagraphWrap::WORD;
    structure.table.emplace();
    structure.table->sourceBytes = 8;
    structure.table->totalColumns = structure.table->cellCount = 1;
    structure.table->cells[0].end = 8;
    fixture.book->chunk = chunk;
    fixture.book->blocks.push_back({{1, 1}, "abcd xyz", {}, {}, {}, format, structure});
    fixture.book->blocks.push_back({{2, 1}, "TAIL", {}, {}, {}, {}, {}});
    fixture.mount();

    auto &table = *fixture.book->blocks[0].structure->table;

    table.cells[0].start = {fixture.source->resource().identity, {std::uint64_t{1} << 63, 0}};
    table.nextRowCursor = {fixture.source->resource().identity, {1, 0}};
    table.edgeAfter = SourceEdge::MORE;

    const auto result = project(fixture, fixture.intent({4, 8}));

    check(result.frame && (*result.frame)->finalEnd && (*result.frame)->rows.size() == 3,
          "full-cell trailing space repeated empty rows instead of finishing the table and following text");

    if (result.frame && (*result.frame)->rows.size() == 3) {
      const auto &rows = (*result.frame)->rows;

      check(std::get<MixedProjectionTextRow>(rows[0]).text.bytes() == "abcd" &&
              std::get<MixedProjectionTextRow>(rows[1]).text.bytes() == "xyz" &&
              std::get<MixedProjectionTextRow>(rows[2]).text.bytes() == "TAIL" &&
              std::get<MixedProjectionTextRow>(rows[1]).begin == 5 &&
              std::get<MixedProjectionTextRow>(rows[1]).end == 8,
            "resumed table row changed text or canonical source offsets");
    }
  }
}

void tableCellSemanticBoundariesAndFailures() {
  for (int mode = 0; mode < 5; ++mode) {
    Fixture fixture;
    MixedParagraphFormat format;
    MixedParagraphStructure structure;

    format.wrap = MixedParagraphWrap::WORD;
    structure.table.emplace();
    structure.table->sourceBytes = 9;
    structure.table->totalColumns = 2;
    structure.table->cellCount = 2;
    structure.table->cells[0].end = 4;
    structure.table->cells[1].begin = 7;
    structure.table->cells[1].end = 9;
    fixture.book->chunk = 1;
    fixture.book->blocks.push_back({{1, 1}, "abcd | \xcc\x81", {}, {}, {}, format, structure});
    fixture.book->rawWrongBlock = mode == 1;
    fixture.book->rawPrematureEnd = mode == 2;
    fixture.book->rawPolicyChange = mode == 3;

    if (mode == 4) {
      fixture.book->rawImage = fixture.image(1, 1);
    }

    fixture.mount();

    auto &table = *fixture.book->blocks[0].structure->table;

    for (auto &cell : table.cells) {
      cell.start = {fixture.source->resource().identity, {std::uint64_t{1} << 63, cell.begin}};
    }

    table.nextRowCursor = {fixture.source->resource().identity, {1, 0}};
    table.edgeAfter = SourceEdge::FINAL_END;

    auto result = project(fixture, fixture.intent({16, 8}));

    if (mode) {
      check(!result.frame && result.frame.error() == SourceError::INVALID_REPLY,
            "table raw cell accepted wrong block, premature end, changed span policy or image");
      continue;
    }

    check(result.frame && (*result.frame)->rows.size() == 1, "semantic table cells failed to produce one row");

    if (result.frame && !(*result.frame)->rows.empty()) {
      const auto &row = std::get<MixedProjectionTextRow>((*result.frame)->rows.front());

      // The projector displays unsupported standalone clusters as '?'; the
      // canonical combining bytes remain represented by their original source map.
      check(row.runs.size() == 2 && row.runs[0].isolatedText && row.runs[1].isolatedText &&
              row.runs[0].isolatedText != row.runs[1].isolatedText && row.runs[1].first == 0 &&
              row.runs[0].isolatedText->bytes() == "abcd" && row.runs[1].isolatedText->bytes() == "?" &&
              row.runs[1].isolatedText->graphemes().size() == 1 && !row.sourceRuns.empty() &&
              row.sourceRuns.back().sourceBegin == 7 && row.sourceRuns.back().sourceEnd == 9 &&
              row.sourceRuns.back().renderedBegin == 4 && row.sourceRuns.back().renderedEnd == 5,
            "cross-cell composition changed the standalone-mark footprint or lost its canonical source bytes");
    }
  }
}

void tableBoundaryAnchorsAvoidLongNeighborAndDividers() {
  constexpr std::size_t LONG_CELL_BYTES = 1024 * 1024;

  for (const bool emptyFirst : {true, false}) {
    Fixture fixture;
    MixedParagraphFormat format;
    MixedParagraphStructure structure;

    fixture.book->admitText(LONG_CELL_BYTES + 4096);
    fixture.book->chunk = 4096;

    const std::string prefix = emptyFirst ? " | " : "ok | ";
    std::string bytes = prefix + std::string(LONG_CELL_BYTES, 'x');

    structure.table.emplace();
    structure.table->sourceBytes = bytes.size();
    structure.table->totalColumns = 2;
    structure.table->cellCount = 2;
    structure.table->header = true;
    structure.table->cells[0].end = emptyFirst ? 0 : 2;
    structure.table->cells[1].begin = prefix.size();
    structure.table->cells[1].end = bytes.size();
    fixture.book->blocks.push_back({{1, 1}, std::move(bytes), {}, {}, {}, format, structure});

    MixedDocumentOptions options;

    options.pageBytes = 64 * 1024;
    options.maxFragments = 2;
    options.maxTextBytes = 8192;
    options.maxSpans = 4;
    fixture.source = *MixedDocumentSource::create(fixture.book, fixture.root, options);

    auto &table = *fixture.book->blocks[0].structure->table;

    for (auto &cell : table.cells) {
      cell.start = {fixture.source->resource().identity, {std::uint64_t{1} << 63, cell.begin}};
    }

    table.nextRowCursor = {fixture.source->resource().identity, {1, 0}};
    table.edgeAfter = SourceEdge::FINAL_END;

    for (const auto offset : emptyFirst ? std::vector<std::uint64_t>{0, 1, 2} : std::vector<std::uint64_t>{2, 3}) {
      auto intent = fixture.intent({16, 1});

      intent.anchor = MixedAnchor{fixture.source->resource(), 1, MixedTextPosition{{1, 1}, offset}};

      const auto before = fixture.book->reads.load();
      auto result = project(fixture, intent);

      check(result.frame && !(*result.frame)->rowOrigins.empty() &&
              (*result.frame)->rowOrigins.front().rowWithinBlock == 0 && fixture.book->reads - before < 16,
            "empty/short-cell boundary replayed the whole long neighbor or resolved to its final line");
    }

    if (!emptyFirst) {
      auto intent = fixture.intent({16, 1});

      intent.anchor = MixedAnchor{fixture.source->resource(), 1, MixedTextPosition{{1, 1}, table.sourceBytes}};

      auto result = project(fixture, intent);

      check(result.frame && !(*result.frame)->rows.empty() &&
              std::get<MixedProjectionTextRow>((*result.frame)->rows.front()).text.bytes().find('-') ==
                std::string_view::npos &&
              (*result.frame)->rowOrigins.front().rowWithinBlock > 0,
            "canonical table EOF anchor resolved to a divider rather than final content");
    }
  }
}

void emptyTableAndQuoteSpacingKeepStructuralRows() {
  Fixture empty;
  MixedParagraphFormat format;
  MixedParagraphStructure structure;

  structure.table.emplace();
  structure.table->cellCount = 1;
  structure.table->totalColumns = 1;
  structure.table->header = true;
  empty.book->blocks.push_back({{1, 1}, {}, {}, {}, {}, format, structure});
  empty.mount();
  empty.book->blocks[0].structure->table->nextRowCursor = {empty.source->resource().identity, {1, 0}};
  empty.book->blocks[0].structure->table->edgeAfter = SourceEdge::FINAL_END;

  auto intent = empty.intent({16, 1});

  intent.anchor = MixedAnchor{empty.source->resource(), 1, MixedTextPosition{{1, 1}, 0}};

  auto result = project(empty, intent);

  check(result.frame && !(*result.frame)->rows.empty() &&
          std::get<MixedProjectionTextRow>((*result.frame)->rows.front()).text.bytes().empty() &&
          (*result.frame)->rowOrigins.front().rowWithinBlock == 0,
        "empty-table origin resolved to its header divider");

  Fixture quote;

  structure = {};
  structure.quoteDepth = 1;
  format.wrap = MixedParagraphWrap::WORD;
  format.spaceBefore = format.spaceAfter = 1;
  quote.book->blocks.push_back({{1, 1}, "quoted", {}, {}, {}, format, structure});
  quote.mount();

  auto quoted = project(quote, quote.intent({16, 8}));

  check(textRows(quoted) == std::vector<std::string>{"\xe2\x94\x82 ", "\xe2\x94\x82 quoted", "\xe2\x94\x82 "},
        "quote guide disappeared from structural blank rows");
}

void structuralGuttersKeepSourceCoordinates() {
  for (const bool quoteInsideList : {false, true}) {
    Fixture fixture;
    MixedParagraphFormat format;
    MixedParagraphStructure structure;

    format.wrap = MixedParagraphWrap::WORD;
    structure.quoteDepth = 1;
    structure.contentIndent = 2;
    structure.quoteIndents[0] = quoteInsideList ? 2 : 0;
    structure.firstLineMarkerOffset = quoteInsideList ? 0 : 2;
    structure.firstLineMarker[0] = '-';
    structure.firstLineMarker[1] = ' ';
    structure.markerBytes = 2;
    fixture.book->chunk = 1;
    fixture.book->blocks.push_back({{1, 1}, "one two three four", {}, {}, {}, format, structure});
    fixture.mount();

    auto result = project(fixture, fixture.intent({12, 8}));

    check(result.frame && (*result.frame)->rows.size() == 3, "nested gutters lost narrow word wrapping");

    if (!result.frame || (*result.frame)->rows.size() != 3) {
      continue;
    }

    const auto &first = std::get<MixedProjectionTextRow>((*result.frame)->rows[0]);
    const auto &second = std::get<MixedProjectionTextRow>((*result.frame)->rows[1]);

    check(first.runs.size() >= 3 && first.runs[0].column == (quoteInsideList ? 2 : 0) &&
            first.runs[1].column == (quoteInsideList ? 0 : 2) && first.runs[2].column == 4,
          "quote and list marker changed their authored container order");
    check(second.runs.size() >= 2 && second.runs[0].column == (quoteInsideList ? 2 : 0) && second.runs[1].column == 4,
          "continuation lost its quote bar or hanging indent");
    check(!first.sourceRuns.empty() && first.sourceRuns.front().sourceBegin == 0 &&
            first.sourceRuns.front().renderedBegin == 6 && second.begin == 8,
          "display-only gutter leaked into authored byte coordinates");
  }

  Fixture code;
  MixedParagraphFormat format;
  MixedParagraphStructure structure;

  format.wrap = MixedParagraphWrap::PREFORMATTED;
  structure.markSoftWrap = true;
  code.book->chunk = 1;
  code.book->blocks.push_back({{1, 1}, "abcdefgh\nx", {}, {}, {}, format, structure});
  code.mount();

  auto result = project(code, code.intent({6, 8}));

  check(textRows(result) == std::vector<std::string>{"abcd", "\xe2\x86\xaa efgh", "x"},
        "code continuation marker escaped soft wrapping or appeared on an authored new line");

  if (result.frame && (*result.frame)->rows.size() == 3) {
    const auto &continuation = std::get<MixedProjectionTextRow>((*result.frame)->rows[1]);

    check(continuation.begin == 4 && !continuation.sourceRuns.empty() &&
            continuation.sourceRuns.front().sourceBegin == 4 && continuation.sourceRuns.front().renderedBegin == 4,
          "code soft-wrap decoration acquired a source byte range");
  }

  Fixture narrow;

  structure.quoteDepth = MixedParagraphStructure::MAX_QUOTE_DEPTH;
  structure.contentIndent = 100000;
  narrow.book->blocks.push_back({{1, 1}, "ab", {}, {}, {}, format, structure});
  narrow.mount();

  auto clamped = project(narrow, narrow.intent({2, 4}));

  check(textRows(clamped) == std::vector<std::string>{"ab"}, "deep gutters prevented narrow layout progress");
}

void paragraphAlignmentInsetsAndSpacing() {
  for (const auto alignment : {MixedParagraphAlignment::LEFT, MixedParagraphAlignment::CENTER,
                               MixedParagraphAlignment::RIGHT, MixedParagraphAlignment::JUSTIFY}) {
    Fixture fixture;
    MixedParagraphFormat format;

    format.wrap = MixedParagraphWrap::WORD;
    format.alignment = alignment;
    fixture.book->blocks.push_back({{1, 1}, "a b cccccccccc", {}, {}, {}, format});
    fixture.mount();

    auto result = project(fixture, fixture.intent({8, 4}));
    const auto expected = alignment == MixedParagraphAlignment::JUSTIFY ? "a      b" : "a b";

    check(result.frame && std::get<MixedProjectionTextRow>((*result.frame)->rows.front()).text.bytes() == expected,
          "paragraph alignment changed words or failed to justify a nonfinal row");

    if (!result.frame) {
      continue;
    }

    const auto &row = std::get<MixedProjectionTextRow>((*result.frame)->rows.front());
    const auto column = alignment == MixedParagraphAlignment::CENTER  ? 2
                        : alignment == MixedParagraphAlignment::RIGHT ? 5
                                                                      : 0;

    check(!row.runs.empty() && row.runs.front().column == column,
          "CENTER/RIGHT did not shift the prepared paint runs inside the paragraph");

    if (alignment == MixedParagraphAlignment::JUSTIFY) {
      check(row.sourceRuns.size() == 4 && row.sourceRuns[2].sourceBegin == 1 && row.sourceRuns[2].sourceEnd == 2,
            "justification spaces lost the original gap source range");
    }
  }

  Fixture fixture;
  MixedParagraphFormat format;

  format.wrap = MixedParagraphWrap::WORD;
  format.leftInset = 0.2;
  format.rightInset = 0.1;
  format.firstLineIndent = -0.1;
  format.spaceBefore = 0.6;
  format.spaceAfter = 99;
  fixture.book->blocks.push_back({{1, 1}, "one two three four", {}, {}, {}, format});
  fixture.book->blocks.push_back({{2, 1}, "end"});
  fixture.mount();

  auto result = project(fixture, fixture.intent({10, 10}));

  check(textRows(result) == std::vector<std::string>{"", "one two", "three", "four", "", "", "end"},
        "nominal paragraph spacing was not rounded/clamped or insets changed Reader wrapping");

  if (result.frame && (*result.frame)->rows.size() == 7) {
    const auto &first = std::get<MixedProjectionTextRow>((*result.frame)->rows[1]);
    const auto &next = std::get<MixedProjectionTextRow>((*result.frame)->rows[2]);
    const auto &after = std::get<MixedProjectionTextRow>((*result.frame)->rows[4]);

    check(first.runs.front().column == 1 && next.runs.front().column == 2 && after.begin == 18 && after.end == 18,
          "hanging first-line inset or paragraph blank-row anchors differ from Reader");
  }
}

void paragraphRowBackgroundSurvivesProjection() {
  Fixture fixture;
  MixedParagraphFormat format;
  const RgbColor background{17, 33, 49};

  format.wrap = MixedParagraphWrap::PREFORMATTED;
  format.rowBackground = background;
  format.spaceBefore = 1;
  format.spaceAfter = 1;
  format.leftInset = 0.25;
  fixture.book->chunk = 1;
  fixture.book->blocks.push_back({{1, 1}, "abcdef\n\nxy", {}, {}, {}, format});
  fixture.book->blocks.push_back({{2, 1}, "normal"});
  fixture.mount();

  auto result = project(fixture, fixture.intent({8, 12}));

  check(result.frame && textRows(result) == std::vector<std::string>{"", "abcdef", "", "xy", "", "normal"},
        "background must not change source text, wrapping or paragraph spacing");
  if (!result.frame || (*result.frame)->rows.size() != 6) {
    return;
  }

  const auto &rows = (*result.frame)->rows;
  for (const auto index : {1u, 2u, 3u}) {
    check(std::get<MixedProjectionTextRow>(rows[index]).rowBackground == background,
          "content row, including empty LF row, lost the paragraph background");
  }
  for (const auto index : {0u, 4u, 5u}) {
    check(!std::get<MixedProjectionTextRow>(rows[index]).rowBackground,
          "structural spacing or following prose inherited the background");
  }

  auto wrapped = project(fixture, fixture.intent({4, 12}));
  check(wrapped.frame.has_value(), "wrapped background projection failed");
  if (wrapped.frame) {
    for (const auto &row : (*wrapped.frame)->rows) {
      const auto &text = std::get<MixedProjectionTextRow>(row);
      if (text.block.value == 1 && text.begin != text.end)
        check(text.rowBackground == background, "wrapped continuation lost its background");
    }
  }
}

void preformattedTabsAndClusterStylePolicy() {
  Fixture fixture;
  MixedParagraphFormat format;

  format.wrap = MixedParagraphWrap::PREFORMATTED;
  fixture.book->chunk = 1;
  fixture.book->blocks.push_back({{1, 1}, "ab\tX\nq\tZ\n", {}, {}, {}, format});
  fixture.mount();

  auto result = project(fixture, fixture.intent({3, 10}));

  check(textRows(result) == std::vector<std::string>{"ab ", " X", "q  ", " Z", ""},
        "PRE did not keep logical tab stops through soft wrap, LF and its final empty row");

  if (result.frame && (*result.frame)->rows.size() == 5) {
    const auto &continuation = std::get<MixedProjectionTextRow>((*result.frame)->rows[1]);

    check(!continuation.sourceRuns.empty() && continuation.sourceRuns.front().sourceBegin == 2 &&
            continuation.sourceRuns.front().sourceEnd == 3,
          "an expanded TAB continuation invented a source offset");
  }

  for (const auto policy : {MixedSpanPolicy::STRICT_BOUNDARIES, MixedSpanPolicy::CLUSTER_FIRST}) {
    Fixture split;

    format.wrap = MixedParagraphWrap::WORD;
    format.spanPolicy = policy;
    split.book->chunk = 1;
    split.book->blocks.push_back({{1, 1}, "a\xcc\x81z", {}, {}, std::pair<std::size_t, std::size_t>{1, 3}, format});
    split.mount();

    auto styled = project(split, split.intent({8, 2}));

    if (policy == MixedSpanPolicy::STRICT_BOUNDARIES) {
      check(!styled.frame && styled.frame.error() == SourceError::INVALID_REPLY,
            "STRICT_BOUNDARIES paragraph policy accepted a style seam inside a grapheme");
    } else {
      check(styled.frame && !std::get<MixedProjectionTextRow>((*styled.frame)->rows.front()).runs.front().style.bold,
            "CLUSTER_FIRST did not retain the first scalar style across chunks");

      auto reveal = split.intent({8, 2});

      reveal.anchor = MixedAnchor{split.source->resource(), 1, MixedTextPosition{{1, 1}, 1}};

      auto invalid = project(split, reveal);

      check(!invalid.frame && invalid.frame.error() == SourceError::INVALID_CURSOR,
            "CLUSTER_FIRST weakened the whole-grapheme anchor contract");

      Fixture pair;

      pair.book->chunk = 1;
      pair.book->blocks.push_back({{1, 1}, "a\r\nb", {}, {}, std::pair<std::size_t, std::size_t>{2, 3}, format});
      pair.mount();

      auto lines = project(pair, pair.intent({8, 3}));

      check(textRows(lines) == std::vector<std::string>{"a", "b"},
            "CLUSTER_FIRST could not carry a CRLF style seam across pages");

      auto middle = pair.intent({8, 2});

      middle.anchor = MixedAnchor{pair.source->resource(), 1, MixedTextPosition{{1, 1}, 2}};

      auto rejected = project(pair, middle);

      check(!rejected.frame && rejected.frame.error() == SourceError::INVALID_CURSOR,
            "CLUSTER_FIRST accepted an anchor at the interior LF of CRLF");
    }
  }
}

void emptyContinuationMustKeepParagraphFormat() {
  for (const bool mismatch : {false, true}) {
    Fixture fixture;
    MixedParagraphFormat format;

    format.wrap = MixedParagraphWrap::WORD;
    fixture.book->blocks.push_back({{1, 1}, "word", {}, {}, {}, format});
    fixture.book->emptyEnd = true;
    fixture.book->mismatchedEnd = mismatch;
    fixture.mount();

    auto intent = fixture.intent({8, 2});

    intent.request = *fixture.source->begin(1, {}, {}, {.maxFragments = 1});

    auto result = project(fixture, intent);

    if (mismatch) {
      check(!result.frame && result.frame.error() == SourceError::INVALID_REPLY,
            "an empty end fragment changed paragraph format across source pages");
    } else {
      check(textRows(result) == std::vector<std::string>{"word"},
            "a matching empty end fragment lost the last paragraph row");
    }
  }
}

void backgroundMismatchAcrossPagesIsRejected() {
  Fixture fixture;
  MixedParagraphFormat format;
  format.rowBackground = RgbColor{2, 4, 6};
  fixture.book->blocks.push_back({{1, 1}, "word", {}, {}, {}, format});
  fixture.book->emptyEnd = true;
  fixture.book->mismatchedBackgroundEnd = true;
  fixture.mount();
  auto intent = fixture.intent({8, 2});
  intent.request = *fixture.source->begin(1, {}, {}, {.maxFragments = 1});

  auto result = project(fixture, intent);
  check(!result.frame && result.frame.error() == SourceError::INVALID_REPLY,
        "an empty end fragment changed paragraph background across source pages");
}

void imageWidthPolicyAndFractionReflow() {
  Fixture tiny;

  tiny.book->blocks.push_back({{1, 1}, {}, tiny.image(120, 100)});
  tiny.book->blocks.push_back({{2, 1}, "after"});
  tiny.mount();
  auto wide = tiny.intent({78, 8});

  wide.geometry.units_per_cell = {10, 20};
  auto original = project(tiny, wide);

  check(original.frame && std::get<MixedProjectionImageRow>((*original.frame)->rows.front()).destination.width == 780 &&
          std::get<MixedProjectionImageRow>((*original.frame)->rows.front()).horizontalOffset == 0 &&
          std::get<MixedProjectionImageRow>((*original.frame)->rows.front()).totalRows == 33,
        "default mixed image scaling or left placement changed");

  MixedProjectionConfig config;

  config.imageMaxWidth = 1280;
  config.imageUpscale = false;
  config.imageCentered = true;
  auto natural = project(tiny, wide, config);

  check(natural.frame && (*natural.frame)->rows.size() == 6 && (*natural.frame)->finalEnd &&
          std::get<MixedProjectionImageRow>((*natural.frame)->rows.front()).destination.width == 120 &&
          std::get<MixedProjectionImageRow>((*natural.frame)->rows.front()).destination.height == 100 &&
          std::get<MixedProjectionImageRow>((*natural.frame)->rows.front()).horizontalOffset == 330 &&
          std::get<MixedProjectionTextRow>((*natural.frame)->rows.back()).text.bytes() == "after",
        "a tiny image was enlarged or displaced following text despite the natural-width policy");

  auto uneven = tiny.intent({77, 8});

  uneven.geometry.units_per_cell = {11, 20};
  auto exact = project(tiny, uneven, config);

  check(exact.frame && std::get<MixedProjectionImageRow>((*exact.frame)->rows.front()).horizontalOffset == 363,
        "image centering rounded to whole cells instead of exact graphics units");

  Fixture large;

  large.book->blocks.push_back({{1, 1}, {}, large.image(2000, 1000)});
  large.mount();
  auto capped = large.intent({200, 3});

  capped.geometry.units_per_cell = {10, 10};
  auto first = project(large, capped, config);

  check(first.frame && std::get<MixedProjectionImageRow>((*first.frame)->rows.front()).destination.width == 1280 &&
          std::get<MixedProjectionImageRow>((*first.frame)->rows.front()).destination.height == 640 &&
          std::get<MixedProjectionImageRow>((*first.frame)->rows.front()).horizontalOffset == 360 &&
          std::get<MixedProjectionImageRow>((*first.frame)->rows.front()).totalRows == 64,
        "a large image ignored its graphics-unit width cap or aspect ratio");

  auto resized = large.intent({80, 3});

  resized.geometry.units_per_cell = {10, 10};
  resized.anchor =
    MixedAnchor{large.source->resource(), 1, MixedImagePosition{{1, 1}, MixedImagePosition::IMAGE_END / 2}};
  auto middle = project(large, resized, config);

  check(middle.frame && std::get<MixedProjectionImageRow>((*middle.frame)->rows.front()).destination.width == 800 &&
          std::get<MixedProjectionImageRow>((*middle.frame)->rows.front()).totalRows == 40 &&
          std::get<MixedProjectionImageRow>((*middle.frame)->rows.front()).rowWithinImage == 20 &&
          std::get<MixedProjectionImageRow>((*middle.frame)->rows.front()).horizontalOffset == 0,
        "image width reflow lost the typed fractional reading position or used the old row count");

  auto impossible = tiny.intent({1, 1});

  impossible.geometry.units_per_cell = {std::numeric_limits<std::int32_t>::max(), 1};
  auto overflow = project(tiny, impossible, config);

  check(!overflow.frame && overflow.frame.error() == SourceError::PAGE_TOO_LARGE,
        "image geometry overflow including the focus gutter reached publication");

  config.imageMaxWidth = -1;
  auto invalid = MixedProjectionWork::create(tiny.source, tiny.intent({8, 2}), config);

  check(!invalid && invalid.error() == SourceError::INVALID_ARGUMENT, "negative image width policy was accepted");
}

bool equalRows(const MixedProjectionFrame &first, const MixedProjectionFrame &second) {
  if (first.rows.size() != second.rows.size() || first.firstAnchor != second.firstAnchor ||
      first.rowOrigins != second.rowOrigins) {
    return false;
  }

  for (std::size_t index = 0; index != first.rows.size(); ++index) {
    const auto &left = first.rows[index];
    const auto &right = second.rows[index];

    if (left.index() != right.index()) {
      return false;
    }

    if (const auto *text = std::get_if<MixedProjectionTextRow>(&left)) {
      const auto &other = std::get<MixedProjectionTextRow>(right);

      if (text->block != other.block || text->begin != other.begin || text->end != other.end ||
          text->text != other.text || text->runs.size() != other.runs.size() ||
          text->sourceRuns.size() != other.sourceRuns.size()) {
        return false;
      }

      for (std::size_t run = 0; run != text->runs.size(); ++run) {
        const auto &a = text->runs[run];
        const auto &b = other.runs[run];

        if (a.column != b.column || a.first != b.first || a.count != b.count || a.style != b.style ||
            a.link != b.link) {
          return false;
        }
      }

      for (std::size_t map = 0; map != text->sourceRuns.size(); ++map) {
        const auto &a = text->sourceRuns[map];
        const auto &b = other.sourceRuns[map];

        if (a.renderedBegin != b.renderedBegin || a.renderedEnd != b.renderedEnd || a.sourceBegin != b.sourceBegin ||
            a.sourceEnd != b.sourceEnd) {
          return false;
        }
      }
    } else {
      const auto &image = std::get<MixedProjectionImageRow>(left);
      const auto &other = std::get<MixedProjectionImageRow>(right);

      if (image.block != other.block || image.image.id() != other.image.id() ||
          image.destination.width != other.destination.width || image.destination.height != other.destination.height ||
          image.rowWithinImage != other.rowWithinImage || image.totalRows != other.totalRows ||
          image.horizontalOffset != other.horizontalOffset) {
        return false;
      }
    }
  }

  return true;
}

void discretionaryHyphensKeepOriginalPositions() {
  Fixture fixture;
  MixedParagraphFormat format;

  format.wrap = MixedParagraphWrap::WORD;
  format.alignment = MixedParagraphAlignment::JUSTIFY;
  format.hyphenation = TextHyphenationLanguage::ENGLISH_US;
  fixture.book->chunk = 1;
  fixture.book->emptyEnd = true;
  fixture.book->blocks.push_back({{1, 1}, "one reformation", {}, {}, {{4, 11}}, format});
  fixture.mount();

  MixedProjectionConfig config;

  config.workBytes = 512;
  config.maxClusterBytes = 16;
  config.maxFrameBytes = 128;

  auto result = project(fixture, fixture.intent({12, 8}), config);

  check(textRows(result) == std::vector<std::string>{"one reforma-", "tion"} && result.more > 0,
        "EN discretionary wrapping did not fill a partial row with a word that fits the next row");

  if (!result.frame || (*result.frame)->rows.size() != 2) {
    return;
  }

  const auto &first = std::get<MixedProjectionTextRow>((*result.frame)->rows[0]);
  const auto &second = std::get<MixedProjectionTextRow>((*result.frame)->rows[1]);
  const auto &hyphen = first.sourceRuns.back();

  check(hyphen.renderedBegin == 11 && hyphen.renderedEnd == 12 && hyphen.sourceBegin == 11 && hyphen.sourceEnd == 11 &&
          first.end == second.begin && second.begin == 11,
        "a virtual hyphen consumed a canonical byte or moved the following row's source mark");
  check(!first.runs.empty() && first.runs.back().style.bold && first.runs.back().count == 8,
        "the virtual hyphen lost the preceding word fragment's style run");

  std::string copied;

  for (const auto &row : (*result.frame)->rows) {
    const auto &text = std::get<MixedProjectionTextRow>(row);

    copied += fixture.book->blocks[0].text.substr(static_cast<std::size_t>(text.begin),
                                                  static_cast<std::size_t>(text.end - text.begin));

    for (const auto &map : text.sourceRuns) {
      if (map.sourceBegin == map.sourceEnd) {
        check(text.text.bytes().substr(map.renderedBegin, map.renderedEnd - map.renderedBegin) == "-",
              "an empty source selection mapped to ordinary word bytes");
        check(map.sourceBegin == second.begin, "hitting the virtual glyph did not resolve its real byte boundary");
      }
    }
  }

  check(copied == "one reformation" && copied.find('-') == std::string::npos,
        "canonical source copy/search text was replaced by the rendered discretionary spelling");

  for (const auto mark : {std::uint64_t{10}, std::uint64_t{11}}) {
    auto reveal = fixture.intent({12, 1});

    reveal.anchor = MixedAnchor{fixture.source->resource(), 1, MixedTextPosition{{1, 1}, mark}};
    const auto actual = project(fixture, reveal, config);
    const auto expected = mark == 10 ? "one reforma-" : "tion";

    check(textRows(actual) == std::vector<std::string>{expected},
          "revealing an original mark on either side of a discretionary break selected the wrong row");
  }

  fixture.book->contextEnabled = true;

  auto local = fixture.intent({12, 1});

  local.origin = (*result.frame)->rowOrigins[1];
  check(textRows(project(fixture, local, config)) == std::vector<std::string>{"tion"},
        "exact row-origin replay forgot discretionary word context");
}

void russianHyphenationFragmentationAndFallbacks() {
  for (const auto chunk : {std::size_t{1}, std::size_t{7}, std::size_t{128}}) {
    Fixture fixture;
    MixedParagraphFormat format;

    format.wrap = MixedParagraphWrap::WORD;
    format.alignment = MixedParagraphAlignment::JUSTIFY;
    format.hyphenation = TextHyphenationLanguage::RUSSIAN;
    fixture.book->chunk = chunk;
    fixture.book->blocks.push_back({{1, 1}, "да черносливом", {}, {}, {}, format});
    fixture.mount();

    MixedProjectionConfig config;

    config.workBytes = 512;
    config.maxClusterBytes = 16;
    config.maxFrameBytes = 128;

    auto result = project(fixture, fixture.intent({10, 8}), config);

    check(textRows(result) == std::vector<std::string>{"да  черно-", "сливом"},
          "RU byte/scalar/fragment seams changed discretionary breaks or final-line alignment");

    if (result.frame && (*result.frame)->rows.size() == 2) {
      const auto &first = std::get<MixedProjectionTextRow>((*result.frame)->rows[0]);
      const auto &second = std::get<MixedProjectionTextRow>((*result.frame)->rows[1]);

      check(first.sourceRuns.back().sourceBegin == 15 && first.sourceRuns.back().sourceEnd == 15 &&
              second.begin == 15 && second.runs.front().column == 0,
            "RU virtual maps used letter indices instead of original UTF-8 byte boundaries");
    }

    auto invalid = fixture.intent({10, 1});

    invalid.anchor = MixedAnchor{fixture.source->resource(), 1, MixedTextPosition{{1, 1}, 14}};
    const auto rejected = project(fixture, invalid, config);

    check(!rejected.frame && rejected.frame.error() == SourceError::INVALID_CURSOR,
          "RU hyphenation accepted a bookmark inside a multibyte scalar");
  }

  for (const auto wrap : {MixedParagraphWrap::WORD, MixedParagraphWrap::GRAPHEME, MixedParagraphWrap::PREFORMATTED}) {
    for (const auto token : {"https://reformation.example", "reformation123", "reformaция", "reforma\xcc\x81tion",
                             "reformation,", "reformation_word"}) {
      Fixture fixture;
      MixedParagraphFormat format;

      format.wrap = wrap;
      format.hyphenation = TextHyphenationLanguage::ENGLISH_US;
      fixture.book->blocks.push_back({{1, 1}, token, {}, {}, {}, format});
      fixture.mount();

      const auto actual = project(fixture, fixture.intent({6, 20}));

      fixture.book->blocks[0].format.hyphenation = TextHyphenationLanguage::NONE;

      const auto reference = project(fixture, fixture.intent({6, 20}));

      check(actual.frame && reference.frame && equalRows(**actual.frame, **reference.frame),
            "unsafe token or non-WORD mode did not preserve the existing grapheme fallback");
    }
  }

  Fixture longWord;
  MixedParagraphFormat format;

  format.wrap = MixedParagraphWrap::WORD;
  format.hyphenation = TextHyphenationLanguage::ENGLISH_US;
  longWord.book->blocks.push_back({{1, 1}, std::string(10000, 'x'), {}, {}, {}, format});
  longWord.mount();

  MixedProjectionConfig config;

  config.workBytes = 512;
  config.maxClusterBytes = 16;
  config.maxFrameBytes = 128;
  const auto bounded = project(longWord, longWord.intent({8, 2}), config);

  check(textRows(bounded) == std::vector<std::string>{"xxxxxxxx", "xxxxxxxx"} && longWord.book->reads < 20,
        "overlong hyphenation tokens read an unbounded word or failed the existing hard-wrap fallback");

  Fixture narrow;

  narrow.book->blocks.push_back({{1, 1}, "reformation", {}, {}, {}, format});
  narrow.mount();

  const auto tiny = project(narrow, narrow.intent({1, 20}), config);

  check(tiny.frame && (*tiny.frame)->rows.size() == 11,
        "a one-cell viewport could not advance when no letter-plus-hyphen break fits");
}

void hyphenationCancellationPreservesQuantumState() {
  Fixture fixture;
  MixedParagraphFormat format;

  format.wrap = MixedParagraphWrap::WORD;
  format.hyphenation = TextHyphenationLanguage::RUSSIAN;
  fixture.book->blocks.push_back({{1, 1}, "представление черносливом", {}, {}, {}, format});
  fixture.book->chunk = 1;
  fixture.mount();

  MixedProjectionConfig config;

  config.workBytes = 512;
  config.maxClusterBytes = 16;
  config.maxFrameBytes = 128;

  auto work = MixedProjectionWork::create(fixture.source, fixture.intent({8, 2}), config);

  check(work.has_value(), "hyphenation cancellation fixture was not admitted");

  if (!work) {
    return;
  }

  std::expected<MixedProjectionStep, SourceError> first;
  std::expected<MixedProjectionStep, SourceError> cancelled;
  std::size_t before{};
  std::thread worker([&] {
    first = (*work)->advance();
    before = fixture.book->reads;

    std::stop_source stop;

    stop.request_stop();
    cancelled = (*work)->advance(stop.get_token());
  });

  worker.join();
  check(first && first->state == MixedProjectionState::MORE && !cancelled &&
          cancelled.error() == SourceError::CANCELLED && fixture.book->reads == before,
        "cancelling a partial hyphenation quantum read more source data or published a partial frame");
}

void hyphenationQuantumPartitionsAgree() {
  for (const auto language : {TextHyphenationLanguage::ENGLISH_US, TextHyphenationLanguage::RUSSIAN}) {
    Fixture fixture;
    MixedParagraphFormat format;

    format.wrap = MixedParagraphWrap::WORD;
    format.alignment = MixedParagraphAlignment::JUSTIFY;
    format.hyphenation = language;

    const bool russian = language == TextHyphenationLanguage::RUSSIAN;
    const std::string word = russian ? "представление" : "reformation";
    std::string fullCapacity;

    while (fullCapacity.size() < WordHyphenation::MAX_WORD_LETTERS * (russian ? 2 : 1)) {
      fullCapacity += word;
    }

    fullCapacity.resize(WordHyphenation::MAX_WORD_LETTERS * (russian ? 2 : 1));
    fixture.book->chunk = 1;
    fixture.book->blocks.push_back(
      {{1, 1}, (russian ? "да " : "one ") + word + " " + fullCapacity + " " + word, {}, {}, {}, format});
    fixture.mount();

    const auto reference = project(fixture, fixture.intent({10, 64}));

    check(reference.frame.has_value(), "full-quantum hyphenation reference did not complete");

    for (const auto quantum : {std::size_t{512}, std::size_t{1024}, std::size_t{2048}}) {
      MixedProjectionConfig config;

      config.workBytes = quantum;
      config.maxClusterBytes = 16;

      const auto actual = project(fixture, fixture.intent({10, 64}), config);

      check(reference.frame && actual.frame && equalRows(**reference.frame, **actual.frame) && actual.more > 0,
            "worker quantum partition changed full-capacity RU/EN word breaks or canonical row maps");
    }
  }
}

void scopedRowsMatchEntry() {
  Fixture fixture;
  MixedParagraphFormat word;

  word.wrap = MixedParagraphWrap::WORD;
  word.alignment = MixedParagraphAlignment::JUSTIFY;
  word.firstLineIndent = 0.25;
  word.leftInset = 0.1;
  word.spaceBefore = 3;
  word.spaceAfter = 2;
  fixture.book->blocks.push_back({{1, 1}, "prefix"});
  fixture.book->blocks.push_back({{2, 1}, "alpha bravo charlie delta a\xcc\x81 end", {}, {}, {{0, 5}}, word});
  fixture.book->blocks.push_back({{3, 1}, {}, fixture.image(7, 11)});
  fixture.book->blocks.push_back({{4, 1}, {}, {}, {}, {}, word});

  auto pre = word;

  pre.wrap = MixedParagraphWrap::PREFORMATTED;
  fixture.book->blocks.push_back({{5, 1}, "\ta\r\n\tlong\tline\n\nend", {}, {}, {}, pre});
  fixture.book->blocks.push_back({{6, 1}, "last"});
  fixture.book->chunk = 1;
  fixture.mount();

  MixedProjectionConfig config;

  config.workBytes = 512;
  config.maxClusterBytes = 16;
  config.maxFrameBytes = 2048;
  config.imageCentered = true;
  config.imageMaxWidth = 6;
  auto all = project(fixture, fixture.intent({8, 200}), config);

  check(all.frame && (*all.frame)->rows.size() > 25, "ENTRY reference for scoped rows failed");

  if (!all.frame) {
    return;
  }

  fixture.book->contextEnabled = true;

  for (std::size_t at = 0; at != (*all.frame)->rows.size(); ++at) {
    for (const auto delta : {std::int64_t{-5}, std::int64_t{0}, std::int64_t{1}, std::int64_t{5}}) {
      auto referenceIntent = fixture.intent({8, 4});
      const auto desired = static_cast<std::int64_t>(at) + delta;

      referenceIntent.absoluteTopRow = static_cast<std::uint64_t>(std::max<std::int64_t>(0, desired));
      auto reference = project(fixture, referenceIntent, config);
      auto local = fixture.intent({8, 4});

      local.origin = (*all.frame)->rowOrigins[at];
      local.anchor = local.origin->blockStart;
      local.rowDelta = delta;
      auto actual = project(fixture, local, config);

      if (!actual.frame || !reference.frame || !equalRows(**actual.frame, **reference.frame)) {
        std::cerr << "scoped ENTRY mismatch at=" << at << " delta=" << delta
                  << " error=" << (actual.frame ? -1 : static_cast<int>(actual.frame.error())) << '\n';
        check(false, "scoped rows/styles/maps/anchors/image positions differ from ENTRY");
        return;
      }

      check(!(*actual.frame)->globalTopRow, "scoped exact provenance fabricated a global row");
    }
  }

  auto end = fixture.intent({8, 12});

  end.tail = true;
  auto actualEnd = project(fixture, end, config);

  fixture.book->contextEnabled = false;
  auto referenceEnd = project(fixture, end, config);

  check(actualEnd.frame && referenceEnd.frame && equalRows(**actualEnd.frame, **referenceEnd.frame),
        "scoped End differs from ENTRY with image and empty/spacing predecessors");

  auto fallback = fixture.intent({8, 4});

  fallback.origin = (*all.frame)->rowOrigins[20];
  fallback.anchor = fallback.origin->blockStart;
  fallback.rowDelta = -6;
  auto missing = project(fixture, fallback, config);

  fixture.book->contextEnabled = true;
  fixture.book->missingContext = 1;
  auto partial = project(fixture, fallback, config);

  check(missing.frame && partial.frame && equalRows(**missing.frame, **partial.frame),
        "missing intermediate context changed ENTRY fallback position");
}

void coldScopedNavigation() {
  Fixture fixture;

  fixture.book->contextEnabled = true;

  for (std::uint64_t index = 0; index != 100; ++index) {
    fixture.book->blocks.push_back({{index + 1, 1}, "x"});
  }

  fixture.mount();

  auto reveal = fixture.intent({8, 4});
  const MixedAnchor mark{fixture.source->resource(), 1, MixedTextPosition{{81, 1}, 0}};

  reveal.request.reveal = mark;
  auto cold = project(fixture, reveal);

  check(cold.frame && (*cold.frame)->rowOrigins.size() == 4,
        "cold reveal did not retain exact block-local row provenance");

  for (const auto delta : {std::int64_t{1}, std::int64_t{-3}}) {
    auto move = fixture.intent({8, 4});

    move.anchor = mark;
    move.origin = MixedProjectionOrigin{mark, 0};
    move.rowDelta = delta;
    fixture.book->reads = 0;

    auto frame = project(fixture, move);

    check(frame.frame && fixture.book->reads <= 8, "cold adjacent scoped navigation traversed the document prefix");

    if (frame.frame) {
      const auto &row = std::get<MixedProjectionTextRow>((*frame.frame)->rows.front());

      check(row.block.value == static_cast<std::uint64_t>(81 + delta) && !(*frame.frame)->globalTopRow,
            "scoped navigation lost its exact row or invented a global origin");
    }
  }

  auto end = fixture.intent({8, 4});

  end.tail = true;
  fixture.book->reads = 0;

  auto tail = project(fixture, end);

  check(tail.frame && fixture.book->reads <= 12, "cold End traversed the document prefix");

  if (tail.frame) {
    check((*tail.frame)->rows.size() == 4 &&
            std::get<MixedProjectionTextRow>((*tail.frame)->rows.front()).block.value == 97 &&
            !(*tail.frame)->globalTopRow,
          "cold End failed to expand a short final block through predecessors");
  }

  auto work = MixedProjectionWork::create(fixture.source, end, {.workBytes = 512});

  check(work.has_value(), "scoped cancellation fixture was not admitted");

  if (work) {
    std::stop_source stop;

    stop.request_stop();
    std::expected<MixedProjectionStep, SourceError> cancelled;
    std::thread worker([&] {
      cancelled = (*work)->advance(stop.get_token());
    });

    worker.join();
    check(!cancelled && cancelled.error() == SourceError::CANCELLED,
          "scoped End ignored cancellation before its first provider callback");
  }

  const auto pinned = cold.frame;
  const auto usage = fixture.root->usage().bytes;
  auto blocker = fixture.root->reserve({fixture.root->options().maxBytes - usage, 0, 0, 0});
  auto denied = MixedProjectionWork::create(fixture.source, end);

  check(blocker && !denied && denied.error() == SourceError::WOULD_BLOCK && pinned &&
          std::get<MixedProjectionTextRow>((*pinned)->rows.front()).block.value == 81,
        "scoped metadata admission damaged the last-good pinned frame");
}

void scopedEndBoundariesAndBadHints() {
  for (const auto count : {std::size_t{0}, std::size_t{1}, std::size_t{2}}) {
    Fixture fixture;

    fixture.book->contextEnabled = true;

    for (std::size_t index = 0; index != count; ++index) {
      fixture.book->blocks.push_back({{index + 1, 1}, {}});
    }

    fixture.mount();
    auto intent = fixture.intent({8, 4});

    intent.tail = true;
    auto result = project(fixture, intent);

    check(result.frame && (*result.frame)->rows.size() == count && (*result.frame)->finalEnd,
          "scoped End failed empty/single/short document boundary");
  }

  for (const auto failure : {0, 1, 2}) {
    Fixture fixture;

    fixture.book->contextEnabled = true;

    for (std::size_t index = 0; index != 8; ++index) {
      fixture.book->blocks.push_back({{index + 1, 1}, "x"});
    }

    fixture.mount();
    auto intent = fixture.intent({8, 4});

    if (failure == 0) {
      fixture.book->wrongLast = 6;
      intent.tail = true;
    } else {
      const MixedAnchor mark{fixture.source->resource(), 1, MixedTextPosition{{6, 1}, 0}};

      intent.origin = MixedProjectionOrigin{mark, 0};
      intent.anchor = mark;
      intent.rowDelta = -20;
      fixture.book->redirectedPredecessor =
        failure == 1 ? std::pair<std::size_t, std::size_t>{5, 3} : std::pair<std::size_t, std::size_t>{4, 5};
    }

    auto result = project(fixture, intent);

    check(!result.frame &&
            (result.frame.error() == SourceError::INVALID_REPLY || result.frame.error() == SourceError::CURSOR_CYCLE) &&
            fixture.book->reads < 12,
          "contradictory last/skipped/cyclic predecessor metadata escaped bounded validation");
  }
}

void scopedImageRowsSurviveFractionQuantization() {
  Fixture fixture;

  fixture.book->contextEnabled = true;
  fixture.book->blocks.push_back({{1, 1}, {}, fixture.image(1, 100000)});
  fixture.mount();
  auto reveal = fixture.intent({1, 4});

  reveal.request.reveal = MixedAnchor{fixture.source->resource(), 1, MixedImagePosition{{1, 1}, 45876}};
  auto cold = project(fixture, reveal);

  check(cold.frame && (*cold.frame)->rowOrigins.front().rowWithinBlock > MixedImagePosition::IMAGE_END,
        "large-image quantized reveal did not retain an exact physical row");

  if (!cold.frame) {
    return;
  }

  auto move = fixture.intent({1, 4});

  move.origin = (*cold.frame)->rowOrigins.front();
  move.anchor = (*cold.frame)->firstAnchor;
  move.rowDelta = -1;
  auto actual = project(fixture, move);
  auto reference = fixture.intent({1, 4});

  reference.absoluteTopRow = move.origin->rowWithinBlock - 1;
  auto expected = project(fixture, reference);

  check(actual.frame && expected.frame && equalRows(**actual.frame, **expected.frame),
        "first image wheel reconstructed an inexact physical row from the typed fraction");
}

void genuineEofRevealBatching() {
  for (const bool imageEnd : {false, true}) {
    Fixture fixture;

    fixture.book->contextEnabled = true;

    for (std::uint64_t index = 0; index != 100; ++index) {
      fixture.book->blocks.push_back({{index + 1, 1}, "line"});
    }

    if (imageEnd) {
      fixture.book->blocks.push_back({{101, 1}, {}, fixture.image(4, 1)});
    } else {
      fixture.book->blocks.push_back({{101, 1}, "x"});
    }

    fixture.mount();
    auto intent = fixture.intent({4, 7});
    const MixedAnchor mark =
      imageEnd ? MixedAnchor{fixture.source->resource(), 1, MixedImagePosition{{101, 1}, MixedImagePosition::IMAGE_END}}
               : MixedAnchor{fixture.source->resource(), 1, MixedTextPosition{{101, 1}, 1}};

    intent.request.reveal = mark;
    auto revealed = project(fixture, intent);

    check(revealed.frame.has_value(), "genuine EOF reveal failed");

    if (!revealed.frame) {
      return;
    }

    const auto move = [&](std::shared_ptr<const MixedProjectionFrame> frame, std::int64_t rows) {
      auto next = fixture.intent({4, 7});

      next.anchor = frame->firstAnchor;
      next.origin = frame->rowOrigins.front();
      next.rowDelta = rows;

      return project(fixture, next);
    };
    auto serial = revealed;
    std::shared_ptr<const MixedProjectionFrame> serial19;

    for (unsigned packet = 0; packet != 20; ++packet) {
      serial = move(*serial.frame, -3);

      if (!serial.frame) {
        check(false, "serial EOF wheel failed");
        return;
      }

      if (packet == 18) {
        serial19 = *serial.frame;
      }
    }

    auto burst = move(*revealed.frame, -60);
    auto first = move(*revealed.frame, -3);
    auto split = first.frame ? move(*first.frame, -57) : first;

    if (burst.frame && split.frame) {
      const auto top = [](const MixedProjectionFrame &frame) {
        return std::visit(
          [](const auto &position) {
            return position.block.value;
          },
          frame.firstAnchor->position);
      };

      std::cout << "EOF genuine reveal image=" << imageEnd << " originRows=" << (*revealed.frame)->rows.size()
                << " serial20=" << top(**serial.frame) << " burst20=" << top(**burst.frame)
                << " split20=" << top(**split.frame) << " serial19=" << top(*serial19) << '\n';
    }

    check(burst.frame && split.frame && equalRows(**serial.frame, **burst.frame) &&
            equalRows(**serial.frame, **split.frame),
          "genuine EOF reveal made twenty upward packets depend on batching");

    check((*revealed.frame)->rows.size() == 7 && (*revealed.frame)->intent.request.reveal == mark,
          "EOF reveal did not normalize its viewport while preserving the requested logical mark");

    auto down = move(*revealed.frame, 3);
    auto up = move(*revealed.frame, -3);
    auto inverse = up.frame ? move(*up.frame, 3) : up;

    check(down.frame && inverse.frame && equalRows(**down.frame, **revealed.frame) &&
            equalRows(**inverse.frame, **revealed.frame),
          "EOF forward clamp or up/down inverse changed the normalized revealed origin");
  }
}

void genuineEofRevealSpacingAndFallback() {
  Fixture fixture;
  MixedParagraphFormat format;

  format.spaceBefore = 2;
  format.spaceAfter = 2;
  fixture.book->contextEnabled = true;
  fixture.book->blocks.push_back({{1, 1}, "p"});
  fixture.book->blocks.push_back({{2, 1}, "ab", {}, {}, {}, format});
  fixture.book->blocks.push_back({{3, 1}, {}, fixture.image(4, 2)});
  fixture.book->blocks.push_back({{4, 1}, "z"});
  fixture.mount();
  const MixedAnchor mark{fixture.source->resource(), 1, MixedTextPosition{{2, 1}, 2}};

  for (const auto height : {9, 12}) {
    auto intent = fixture.intent({4, height});

    intent.request.reveal = mark;
    auto actual = project(fixture, intent);
    auto end = fixture.intent({4, height});

    end.tail = true;
    fixture.book->contextEnabled = false;
    auto reference = project(fixture, end);

    fixture.book->contextEnabled = true;
    check(actual.frame && reference.frame && equalRows(**actual.frame, **reference.frame) &&
            (*actual.frame)->intent.request.reveal == mark && (*actual.frame)->rows.size() == 9,
          "near-EOF nonfinal reveal lost its mark, spacing, image suffix or short-book origin");
  }

  fixture.book->missingContext = 0;
  auto intent = fixture.intent({4, 9});

  intent.request.reveal = mark;
  auto missing = project(fixture, intent);

  fixture.book->contextEnabled = false;
  auto end = fixture.intent({4, 9});

  end.tail = true;
  auto reference = project(fixture, end);

  check(missing.frame && reference.frame && equalRows(**missing.frame, **reference.frame) &&
          (*missing.frame)->globalTopRow == 0 && (*missing.frame)->intent.request.reveal == mark,
        "genuine EOF backfill with missing predecessor context failed its ENTRY fallback");
}
} // namespace

int main() {
  try {
    flowAndRowNavigation();
    simultaneousImagesSurviveSourceReplacement();
    splitUtf8AndLongParagraph();
    stylesControlsAndFailures();
    anchorsGeometryAndCredits();
    remappedTextImageReveals();
    remappedTextPositionStillRequiresExistingBytes();
    temporaryTailAndUnknownOrigin();
    impossibleWorkOverlap();
    crlfBoundariesAcrossQuanta();
    quadraticSourceValidationAdmission();
    deferredCrAtExactQuantumBoundary();
    wordParagraphsAndOriginalPositions();
    ordinarySourcePageCapacityRemainsCompact();
    tableRowsStreamCellsWithOriginalOffsets();
    tableAfterSpacingKeepsSemanticEnd();
    tableWordBoundaryResumesAfterFullCellRow();
    tableCellSemanticBoundariesAndFailures();
    tableBoundaryAnchorsAvoidLongNeighborAndDividers();
    emptyTableAndQuoteSpacingKeepStructuralRows();
    structuralGuttersKeepSourceCoordinates();
    paragraphAlignmentInsetsAndSpacing();
    discretionaryHyphensKeepOriginalPositions();
    russianHyphenationFragmentationAndFallbacks();
    hyphenationCancellationPreservesQuantumState();
    hyphenationQuantumPartitionsAgree();
    paragraphRowBackgroundSurvivesProjection();
    preformattedTabsAndClusterStylePolicy();
    emptyContinuationMustKeepParagraphFormat();
    backgroundMismatchAcrossPagesIsRejected();
    imageWidthPolicyAndFractionReflow();
    coldScopedNavigation();
    scopedRowsMatchEntry();
    scopedEndBoundariesAndBadHints();
    scopedImageRowsSurviveFractionQuantization();
    genuineEofRevealBatching();
    genuineEofRevealSpacingAndFallback();
  } catch (const std::exception &error) {
    std::cerr << "projection fixture failed: " << error.what() << '\n';
    return EXIT_FAILURE;
  }

  return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}

// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "../src/widgets/mixed_document_view_state.hpp"
#include <doctest.h>
#include <portals/layout_snapshot.hpp>
#include <portals/ui.hpp>
#include <portals/ui_mixed_document.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <functional>
#include <limits>
#include <source_location>
#include <stdexcept>
#include <thread>
#include <type_traits>

namespace {
using namespace portals;

template <class T, class E>
T take(std::expected<T, E> result, std::source_location origin = std::source_location::current()) {
  INFO("checked call at line ", origin.line());
  REQUIRE(result);

  if constexpr (!std::is_void_v<T>) {
    return std::move(*result);
  }
}

class Executor final : public BackgroundExecutor {
public:
  std::shared_ptr<BackgroundJob> job;
  std::uint64_t epoch{};
  unsigned submissions{};
  unsigned attempts{};
  bool blocked{};

  std::expected<BackgroundTicket, BackgroundError> submit(std::unique_ptr<BackgroundJob> &input) override {
    ++attempts;

    if (job || blocked) {
      return std::unexpected(BackgroundError::WOULD_BLOCK);
    }

    job = std::move(input);
    ++submissions;

    return BackgroundTicket(job);
  }

  void service() noexcept override {
  }

  std::uint64_t capacityEpoch() const noexcept override {
    return epoch;
  }

  void runOne() {
    auto running = std::exchange(job, {});

    if (!running) {
      return;
    }

    std::expected<void, AsyncError> result;
    std::thread worker([&] {
      running->run(running->stopToken());
      result = running->publish();
    });

    worker.join();
    CHECK((result || result.error() == AsyncError::CANCELLED || result.error() == AsyncError::CLOSED));
    ++epoch;
  }
};

class Provider final : public MixedDocumentProvider {
  SourceCredit credit_;
  std::shared_ptr<SourceBudget> root_;

public:
  Provider(std::shared_ptr<SourceBudget> root, RasterImage value) : root_(std::move(root)), image(std::move(value)) {
    credit_ = take(root_->reserve({4096, 0, 0, 0}));
  }

  RasterImage image;
  std::atomic<unsigned> reads{};
  std::atomic<unsigned> resolves{};
  std::function<void()> onRead;
  bool failed{};
  bool invalidRevision{};
  bool remapping{};
  std::optional<CellStyle> explicitStyle;
  MixedParagraphFormat format;
  std::uint64_t dataRevision{1};
  std::string_view first{"before\n"};
  std::string_view last{"after\nlast\n"};
  std::optional<ModelResource> linkResource;
  bool multipleLinks{};
  bool contextEnabled{};

  std::shared_ptr<SourceBudget> budget() const noexcept override {
    return root_;
  }

  bool hasGlobalOrigin() const noexcept override {
    return true;
  }

  bool remapsAnchors() const noexcept override {
    return remapping;
  }

  std::expected<MixedReadResult, SourceError> read(const MixedReadCommand &command, MixedSliceBuilder &builder,
                                                   std::stop_token stop) override {
    ++reads;

    if (onRead) {
      onRead();
    }

    if (stop.stop_requested()) {
      return std::unexpected(SourceError::CANCELLED);
    }
    if (failed) {
      return std::unexpected(SourceError::IO_ERROR);
    }
    if (invalidRevision || command.revision.dataRevision != dataRevision) {
      return std::unexpected(SourceError::REVISION_CHANGED);
    }

    auto block = command.start.kind == SourceAnchorKind::ENTRY ? 0 : command.start.cursor.token[0];
    auto offset = command.start.kind == SourceAnchorKind::ENTRY ? 0 : command.start.cursor.token[1];

    if (block > 3) {
      return std::unexpected(SourceError::INVALID_CURSOR);
    }

    while (block < 3 && builder.remainingFragments()) {
      if (block == 1) {
        auto result = builder.image({2, 1}, image);

        if (!result) {
          return std::unexpected(result.error());
        }

        ++block;
        offset = 0;

        continue;
      }

      const auto text = block == 0 ? first : last;

      if (offset > text.size()) {
        return std::unexpected(SourceError::INVALID_CURSOR);
      }

      const auto count = std::min(text.size() - static_cast<std::size_t>(offset), builder.remainingTextBytes());

      if (!count && offset != text.size()) {
        break;
      }

      std::array<MixedTextSpan, 4> link{};
      std::span<const MixedTextSpan> spans;

      if (block == 0 && multipleLinks && linkResource) {
        constexpr std::array<std::size_t, 5> BOUNDARIES{0, 4, 10, 14, 18};
        std::size_t used{};

        for (std::size_t index = 0; index != link.size(); ++index) {
          const auto begin = std::max<std::size_t>(offset, BOUNDARIES[index]);
          const auto end = std::min<std::size_t>(offset + count, BOUNDARIES[index + 1]);

          if (begin < end) {
            auto &span = link[used++];

            span.begin = begin - offset;
            span.end = end - offset;
            span.style.foreground = RgbColor{17, 53, 91};
            span.style.bold = index == 1;
            span.link = MixedAnchor{*linkResource, command.revision.dataRevision,
                                    MixedTextPosition{{3, 1},
                                                      index < 2    ? 0u
                                                      : index == 2 ? 6u
                                                                   : 7u}};
          }
        }

        spans = std::span(link.data(), used);
      } else if (block == 0 && offset == 0 && count && linkResource) {
        link[0].end = count;
        link[0].link = MixedAnchor{*linkResource, command.revision.dataRevision, MixedTextPosition{{3, 1}, 0}};
        spans = std::span(link.data(), 1);
      }

      if (explicitStyle && count) {
        if (spans.empty()) {
          link[0].end = count;
          spans = std::span(link.data(), 1);
        }

        for (std::size_t index = 0; index < spans.size(); ++index) {
          link[index].style = *explicitStyle;
        }
      }

      auto result = builder.text({block + 1, 1}, offset, text.substr(offset, count), offset + count == text.size(),
                                 spans, {}, block == 0 ? format : MixedParagraphFormat{});

      if (!result) {
        return std::unexpected(result.error());
      }

      offset += count;

      if (offset == text.size()) {
        ++block;
        offset = 0;
      }
    }

    return MixedReadResult{{command.revision.source, {block, offset}},
                           block == 3 ? SourceEdge::FINAL_END : SourceEdge::MORE};
  }

  std::expected<MixedAnchorResolution, SourceError> resolve(const MixedAnchor &anchor, std::uint64_t revision,
                                                            std::stop_token) override {
    ++resolves;

    const auto block = std::visit(
      [](const auto &position) {
        return position.block;
      },
      anchor.position);

    if (anchor.revision != revision && !remapping) {
      return std::unexpected(SourceError::REVISION_CHANGED);
    }
    if (!block.value || block.value > 3 || block.generation != 1) {
      return std::unexpected(SourceError::ROW_NOT_FOUND);
    }

    auto mapped = anchor;
    mapped.revision = revision;

    MixedAnchorResolution result{mapped, {anchor.resource.identity, {block.value - 1, 0}}};

    if (contextEnabled) {
      const auto start = [&](std::uint64_t id) -> MixedAnchor {
        if (id == 2) {
          return {anchor.resource, revision, MixedImagePosition{{id, 1}, 0}};
        }

        return {anchor.resource, revision, MixedTextPosition{{id, 1}, 0}};
      };

      result.context =
        MixedBlockContext{block.value > 1 ? std::optional(start(block.value - 1)) : std::nullopt, start(3)};
    }

    return result;
  }
};

class Renderer final : public RasterRenderer {
public:
  RasterWriterProfile profile() const noexcept override {
    return {1, 1, true, true, true};
  }

  std::expected<RasterPayload, SceneWriterError> prepare(const RasterCommand &, RasterPreparation &,
                                                         std::stop_token) override {
    return std::unexpected(SceneWriterError{SceneWriterErrorKind::PREPARATION_FAILED});
  }
};

struct Fixture {
  Executor executor;
  std::shared_ptr<SourceBudget> budget = take(SourceBudget::create({.maxBytes = 64 * 1024 * 1024}));
  RasterContext images = take(RasterContext::create({.budget = budget}));
  std::shared_ptr<Provider> provider;
  std::shared_ptr<MixedDocumentSource> source;
  std::unique_ptr<Application> app;
  std::unique_ptr<ManagedScene> scene;
  ui::Ref<MixedDocumentView> reference;
  ui::Ref<Button> other;
  Node<MixedDocumentView> node;
  CellSize size{9, 6};

  explicit Fixture(bool remapping = false, MixedDocumentViewConfig config = {}, CanvasPixelSize metrics = {1, 2}) {
    auto buffer = take(images.makeBuffer({4, 12}));

    provider = std::make_shared<Provider>(budget, take(std::move(buffer).seal()));
    provider->remapping = remapping;
    source = take(MixedDocumentSource::create(provider, budget));

    ApplicationOptions options;

    options.backgroundExecutor = &executor;
    options.raster.emplace();
    options.raster->renderer = std::make_shared<Renderer>();
    options.raster->writer.geometry = {metrics, 1, RasterGeometryProvenance::EXPLICIT_OVERRIDE, images.domainId()};
    options.raster->writer.profile = options.raster->renderer->profile();
    options.raster->writer.limits.max_output_bytes = options.terminal.max_output_bytes;
    options.raster->writer.output_capacity_bytes = options.terminal.max_output_bytes;
    app = take(Application::create(options));
    scene = take(ManagedScene::create(*app));
    take(ui::mount(
      *scene, ui::vbox(ui::mixedDocument(reference, source, 1, config).flex(1), ui::button(other, "Other").onClick([] {
      }))));
    node = reference.node();
    take(scene->focus(node));
  }

  ~Fixture() {
    scene.reset();
    executor.runOne();
    app.reset();
  }

  void service() {
    take(app->scheduler().dispatch());
    take(scene->afterDispatch(*app));
  }

  void pump() {
    service();
    take(scene->prepare(*app, size));

    if (!scene->usesPreparedLayout()) {
      return;
    }

    const auto bounds = take(CellRect::from({}, size));

    for (unsigned pass = 0; pass != 3; ++pass) {
      take(app->tree().consumeFrameRequest());

      std::optional<LayoutSnapshot> snapshot;

      take(app->tree().frame([&] {
        take(layoutTree(app->tree(), app->root(), bounds, bounds));
        snapshot = take(scene->usesGeometrySnapshot()
                          ? LayoutSnapshot::capture(app->tree(), app->root(), LayoutSnapshotProfile::GEOMETRY)
                          : LayoutSnapshot::capture(app->tree(), app->root()));
      }));
      take(scene->prepareViews(*app, *snapshot));

      if (take(app->tree().consumeFrameRequest()) != Invalidation::LAYOUT) {
        break;
      }
    }

    take(scene->completedLayout(*app));
  }

  void settle(unsigned turns = 24) {
    for (unsigned index = 0; index < turns; ++index) {
      pump();
      executor.runOne();
    }

    pump();
  }

  void input(KeyEvent event) {
    // Match Application's semantic interception followed by ordinary router delivery.
    if (!take(scene->input(*app, event))) {
      take(app->router().dispatch(event));
    }
  }

  std::shared_ptr<const detail::MixedProjectionFrame> frame() {
    std::shared_ptr<const detail::MixedProjectionFrame> result;

    take(app->tree().read(node, [&](const MixedDocumentView &view) {
      result = detail::MixedViewAccess::state(view).frame;
    }));

    return result;
  }
};

class Capture final : public PaintContext, public RasterPaintContext {
public:
  explicit Capture(RasterPaintGeometry value) : metrics(value) {
  }

  RasterPaintGeometry metrics;
  std::size_t images{};
  std::vector<std::string> text;
  std::vector<CellStyle> textStyles;
  std::vector<CellPoint> textOrigins;
  std::vector<CellRect> textClips;
  std::vector<FillCommand> fills;
  std::vector<std::string> order;
  std::vector<CanvasPixelRect> destinations;
  std::vector<CanvasPixelRect> clips;
  std::vector<CellRect> cellClips;

  std::expected<void, TreeError> submit(std::span<const RenderCommand> commands) override {
    for (const auto &command : commands) {
      if (const auto *fill = std::get_if<FillCommand>(&command)) {
        fills.push_back(*fill);
        order.push_back(fill->style.background == RgbColor{17, 33, 49} ? "B" : "F");
      } else if (const auto *run = std::get_if<TextCommand>(&command)) {
        order.push_back(std::string(run->text.bytes()));
        text.emplace_back(run->text.bytes());
        textStyles.push_back(run->style);
        textOrigins.push_back(run->origin);
        textClips.push_back(run->clip);
      }
    }

    return {};
  }

  RasterPaintContext *rasterPaint() noexcept override {
    return this;
  }

  RasterPaintGeometry geometry() const noexcept override {
    return metrics;
  }

  std::expected<void, RasterError> submit(RasterCommand command) override {
    CHECK(command.image.valid());
    destinations.push_back(command.destination);
    clips.push_back(command.clip);
    cellClips.push_back(command.cell_clip);
    ++images;

    return {};
  }
};
} // namespace

TEST_CASE("paragraph backgrounds fill clipped content rows before text, without coloring spacing") {
  Fixture f;
  const RgbColor background{17, 33, 49};

  f.provider->first = "one\n\ntwo";
  f.provider->format.wrap = MixedParagraphWrap::PREFORMATTED;
  f.provider->format.rowBackground = background;
  f.provider->format.spaceBefore = 1;
  f.provider->format.spaceAfter = 1;
  f.settle();
  REQUIRE(f.frame());
  Capture capture(*f.app->rasterGeometry());

  take(f.app->tree().frame([&] {
    take(f.app->tree().paint(f.node, capture));
  }));

  std::vector<FillCommand> rows;
  std::copy_if(capture.fills.begin(), capture.fills.end(), std::back_inserter(rows), [&](const auto &fill) {
    return fill.style.background == background;
  });
  REQUIRE(rows.size() == 3);
  for (std::size_t index = 0; index != rows.size(); ++index) {
    CHECK(rows[index].area == *CellRect::from({1, static_cast<int>(index + 1)}, {f.size.width - 1, 1}));
    CHECK(rows[index].clip == *CellRect::from({1, 0}, {f.size.width - 1, f.size.height - 1}));
  }
  const auto firstText = std::find(capture.order.begin(), capture.order.end(), "one");
  REQUIRE(firstText != capture.order.end());
  CHECK(std::find(capture.order.begin(), firstText, "B") != firstText);
}

TEST_CASE("mixed view mounts cold and paints only committed text/image state") {
  Fixture f;
  CHECK(f.provider->reads == 0);
  CHECK(f.scene->usesPreparedLayout());
  CHECK(f.scene->usesGeometrySnapshot());
  CHECK(f.reference.node() == f.node);
  CHECK(f.app->rasterGeometry()->resource_domain == f.images.domainId());
  f.settle();
  REQUIRE(f.frame());
  const auto reads = f.provider->reads.load();
  Capture capture(*f.app->rasterGeometry());

  take(f.app->tree().frame([&] {
    take(f.app->tree().paint(f.node, capture));
  }));

  CHECK(capture.images == 1);
  CHECK(std::find(capture.text.begin(), capture.text.end(), ">") != capture.text.end());
  CHECK(f.provider->reads == reads);
}

TEST_CASE("mixed image view policy reaches projection and centers Canvas placement without moving its clip twice") {
  MixedDocumentViewConfig config;
  std::int32_t width = 4;
  std::int32_t left = 13;

  config.imageUpscale = false;
  config.imageCentered = true;
  SUBCASE("natural width") {
  }
  SUBCASE("graphics-unit width cap") {
    config.imageMaxWidth = width = 2;
    left = 14;
  }

  Fixture f(false, config, {3, 2});

  f.size = {9, 10};
  f.settle();
  const auto reads = f.provider->reads.load();
  Capture capture(*f.app->rasterGeometry());

  take(f.app->tree().frame([&] {
    take(f.app->tree().paint(f.node, capture));
  }));
  REQUIRE(capture.destinations.size() == 1);
  CHECK(capture.destinations.front() == CanvasPixelRect{left, 2, width, width * 3});
  CHECK(capture.clips.front() == capture.destinations.front());
  CHECK(capture.cellClips.front().origin() == CellPoint{1, 1});
  CHECK(capture.cellClips.front().size().width == 8);
  CHECK(f.provider->reads == reads);

  f.size.width = 13;
  f.settle();
  Capture resized(*f.app->rasterGeometry());

  take(f.app->tree().frame([&] {
    take(f.app->tree().paint(f.node, resized));
  }));
  REQUIRE(resized.destinations.size() == 1);
  CHECK(resized.destinations.front() == CanvasPixelRect{left + 6, 2, width, width * 3});
}

TEST_CASE("mixed view follows a typed text link with F6 and Enter") {
  Fixture f;
  f.provider->linkResource = f.source->resource();
  f.settle();
  REQUIRE(f.frame());
  f.input(KeyEvent{.key = InputKey::F6});
  f.input(KeyEvent{.key = InputKey::ENTER});
  f.settle();

  const auto status = take(mixedDocumentViewStatus(f.app->tree(), f.node));
  REQUIRE(status.anchor);
  REQUIRE(std::holds_alternative<MixedTextPosition>(status.anchor->position));
  CHECK(status.anchor->resource == f.source->resource());
  CHECK(std::get<MixedTextPosition>(status.anchor->position).block == RowId{3, 1});
  CHECK(std::get<MixedTextPosition>(status.anchor->position).byteOffset == 0);
  CHECK_FALSE(status.error);
  CHECK(f.provider->resolves > 0);

  const auto reads = f.provider->reads.load();
  const auto resolves = f.provider->resolves.load();
  Capture capture(*f.app->rasterGeometry());
  take(f.app->tree().frame([&] {
    take(f.app->tree().paint(f.node, capture));
  }));
  CHECK(std::find(capture.text.begin(), capture.text.end(), "after") != capture.text.end());
  CHECK(std::find(capture.text.begin(), capture.text.end(), "last") != capture.text.end());
  CHECK(f.provider->reads == reads);
  CHECK(f.provider->resolves == resolves);
}

TEST_CASE("mixed links start unselected and navigate typed targets across wrapped style runs") {
  Fixture f;

  f.size = {9, 10};
  f.provider->first = "AAAAaAAAaaBBBBCCCC";
  f.provider->multipleLinks = true;
  f.provider->linkResource = f.source->resource();
  f.settle();
  REQUIRE(f.frame());
  const auto origin = take(mixedDocumentViewStatus(f.app->tree(), f.node)).anchor;
  const auto reads = f.provider->reads.load();
  const auto target = [&](std::uint64_t offset) {
    return MixedAnchor{f.source->resource(), 1, MixedTextPosition{{3, 1}, offset}};
  };

  CHECK_FALSE(take(selectedMixedDocumentLink(f.app->tree(), f.node)));

  SUBCASE("Enter before selection never follows an implicit first link") {
    f.input(KeyEvent{.key = InputKey::ENTER});
    f.settle();
    CHECK(take(mixedDocumentViewStatus(f.app->tree(), f.node)).anchor == origin);
    CHECK(f.provider->resolves == 0);
    CHECK(f.provider->reads == reads);
  }
  SUBCASE("forward visits each adjacent typed target once and highlights the entire selection") {
    f.input(KeyEvent{.key = InputKey::F6});
    CHECK(take(selectedMixedDocumentLink(f.app->tree(), f.node)) == target(0));

    CellStyle selected;

    take(f.app->tree().read(f.node, [&](const MixedDocumentView &view) {
      selected =
        view.computedStyle() ? view.computedStyle()->selected : detail::MixedViewAccess::state(view).style.focused;
      selected.underline = true;
    }));

    Capture capture(*f.app->rasterGeometry());

    take(f.app->tree().frame([&] {
      take(f.app->tree().paint(f.node, capture));
    }));
    CHECK(std::count(capture.textStyles.begin(), capture.textStyles.end(), selected) == 3);

    f.input(KeyEvent{.key = InputKey::F6});
    CHECK(take(selectedMixedDocumentLink(f.app->tree(), f.node)) == target(6));
    f.input(KeyEvent{.key = InputKey::F6});
    CHECK(take(selectedMixedDocumentLink(f.app->tree(), f.node)) == target(7));
    f.input(KeyEvent{.key = InputKey::F6});
    CHECK(take(selectedMixedDocumentLink(f.app->tree(), f.node)) == target(0));
    CHECK(f.provider->reads == reads);
  }
  SUBCASE("backward begins with the last target and skips its wrapped continuation") {
    f.input(KeyEvent{.key = InputKey::F6, .modifiers = {.shift = true}});
    CHECK(take(selectedMixedDocumentLink(f.app->tree(), f.node)) == target(7));
    f.input(KeyEvent{.key = InputKey::F6, .modifiers = {.shift = true}});
    CHECK(take(selectedMixedDocumentLink(f.app->tree(), f.node)) == target(6));
    f.input(KeyEvent{.key = InputKey::F6, .modifiers = {.shift = true}});
    CHECK(take(selectedMixedDocumentLink(f.app->tree(), f.node)) == target(0));
    CHECK(f.provider->reads == reads);
  }
}

TEST_CASE("mixed link selection belongs to its committed frame and survives only failed replacement") {
  Fixture f;

  f.size = {9, 10};
  f.provider->first = "AAAAaAAAaaBBBBCCCC";
  f.provider->multipleLinks = true;
  f.provider->linkResource = f.source->resource();
  f.settle();
  take(selectMixedDocumentLink(*f.scene, f.node));
  take(selectMixedDocumentLink(*f.scene, f.node));
  const auto selected = take(selectedMixedDocumentLink(f.app->tree(), f.node));

  REQUIRE(selected);
  CHECK(std::get<MixedTextPosition>(selected->position).byteOffset == 6);
  const auto oldFrame = f.frame();

  SUBCASE("same-revision preparation failure preserves the selected last-good target") {
    f.provider->failed = true;
    take(scrollMixedDocument(*f.scene, f.node, 1));
    f.settle();
    CHECK(f.frame() == oldFrame);
    CHECK(take(mixedDocumentViewStatus(f.app->tree(), f.node)).error == SourceError::IO_ERROR);
    CHECK(take(selectedMixedDocumentLink(f.app->tree(), f.node)) == selected);
  }
  SUBCASE("a new complete viewport clears selection and Enter cannot activate a shifted index") {
    take(scrollMixedDocument(*f.scene, f.node, 1));
    f.settle();
    CHECK(f.frame() != oldFrame);
    CHECK_FALSE(take(selectedMixedDocumentLink(f.app->tree(), f.node)));
    const auto origin = take(mixedDocumentViewStatus(f.app->tree(), f.node)).anchor;
    const auto resolves = f.provider->resolves.load();

    f.input(KeyEvent{.key = InputKey::ENTER});
    f.settle();
    CHECK(take(mixedDocumentViewStatus(f.app->tree(), f.node)).anchor == origin);
    CHECK(f.provider->resolves == resolves);
  }
}

TEST_CASE("mixed link facade preserves application history without source reads") {
  Fixture f;
  CHECK_FALSE(take(selectMixedDocumentLink(*f.scene, f.node)));
  CHECK_FALSE(take(selectedMixedDocumentLink(f.app->tree(), f.node)));
  CHECK(f.provider->reads == 0);

  f.provider->linkResource = f.source->resource();
  f.settle();
  const auto origin = take(mixedDocumentViewStatus(f.app->tree(), f.node)).anchor;
  REQUIRE(origin);
  const auto before = f.provider->reads.load();
  CHECK(take(selectMixedDocumentLink(*f.scene, f.node)));
  const auto target = take(selectedMixedDocumentLink(f.app->tree(), f.node));
  REQUIRE(target);
  CHECK(target->resource == f.source->resource());
  CHECK(f.provider->reads == before);

  take(revealMixedDocument(*f.scene, f.node, *target));
  f.settle();
  CHECK(take(mixedDocumentViewStatus(f.app->tree(), f.node)).anchor == target);
  take(revealMixedDocument(*f.scene, f.node, *origin));
  f.settle();
  CHECK(take(mixedDocumentViewStatus(f.app->tree(), f.node)).anchor == origin);

  auto replacementProvider = std::make_shared<Provider>(f.budget, f.provider->image);
  auto replacement = take(MixedDocumentSource::create(replacementProvider, f.budget));
  take(setMixedDocumentModel(*f.scene, f.node, replacement));
  CHECK_FALSE(take(selectedMixedDocumentLink(f.app->tree(), f.node)));
  CHECK_FALSE(take(selectMixedDocumentLink(*f.scene, f.node, true)));
  CHECK(replacementProvider->reads == 0);

  take(f.scene->remove(f.node));
  const auto missing = selectedMixedDocumentLink(f.app->tree(), f.node);
  const auto selection = selectMixedDocumentLink(*f.scene, f.node);
  REQUIRE_FALSE(missing);
  REQUIRE_FALSE(selection);
  CHECK(std::get<TreeError>(selection.error().cause) == missing.error());
}

TEST_CASE("mixed replacement retains the old owner without painting a different book") {
  Fixture f;
  f.settle();
  const auto old = f.frame();
  REQUIRE(old);
  auto provider = std::make_shared<Provider>(f.budget, f.provider->image);
  auto source = take(MixedDocumentSource::create(provider, f.budget));
  take(setMixedDocumentModel(*f.scene, f.node, source));

  Capture capture(*f.app->rasterGeometry());
  take(f.app->tree().frame([&] {
    take(f.app->tree().paint(f.node, capture));
  }));

  CHECK(f.frame() == old);
  CHECK(capture.images == 0);
  CHECK(std::find(capture.text.begin(), capture.text.end(), "before") == capture.text.end());
  CHECK(provider->reads == 0);
}

TEST_CASE("mixed presentation revision preserves a proven remappable logical position") {
  Fixture f(true);
  f.settle();
  take(scrollMixedDocument(*f.scene, f.node, 3));
  f.settle();
  const auto before = take(mixedDocumentViewStatus(f.app->tree(), f.node)).anchor;
  REQUIRE(before);
  REQUIRE(std::holds_alternative<MixedImagePosition>(before->position));
  f.provider->dataRevision = 2;
  take(setMixedDocumentModel(*f.scene, f.node, f.source, 2));
  f.settle();
  const auto after = take(mixedDocumentViewStatus(f.app->tree(), f.node)).anchor;
  REQUIRE(after);
  CHECK(after->revision == 2);
  CHECK(after->position == before->position);
  CHECK(f.provider->resolves > 0);
}

TEST_CASE("mixed queued scroll remains relative to a pending typed reveal") {
  Fixture sequential;
  sequential.settle();
  const MixedAnchor first{sequential.source->resource(), 1, MixedImagePosition{{2, 1}, 0}};
  take(revealMixedDocument(*sequential.scene, sequential.node, first));
  sequential.settle();
  take(scrollMixedDocument(*sequential.scene, sequential.node, 1));
  sequential.settle();
  const auto expected = take(mixedDocumentViewStatus(sequential.app->tree(), sequential.node)).anchor;
  REQUIRE(expected);

  Fixture combined;
  combined.settle();
  const MixedAnchor second{combined.source->resource(), 1, MixedImagePosition{{2, 1}, 0}};
  take(revealMixedDocument(*combined.scene, combined.node, second));
  take(scrollMixedDocument(*combined.scene, combined.node, 1));
  combined.settle();
  const auto actual = take(mixedDocumentViewStatus(combined.app->tree(), combined.node)).anchor;
  REQUIRE(actual);
  CHECK(actual->position == expected->position);
}

TEST_CASE("mixed wheel bursts keep visible progress while completions and input overlap") {
  std::string text;
  MixedDocumentViewConfig config;

  SUBCASE("ordinary worker quantum") {
  }

  SUBCASE("projection spans multiple worker quanta") {
    config.workBytes = 1024;
  }

  for (unsigned row = 0; row != 1000; ++row) {
    text += "line\n";
  }

  Fixture f(false, config);

  f.provider->last = text;
  f.settle();
  REQUIRE(take(mixedDocumentViewStatus(f.app->tree(), f.node)).firstRow == 0);

  constexpr unsigned WHEEL_EVENTS = 80;
  constexpr std::int64_t ROWS_PER_EVENT = 3;
  std::uint64_t visibleProgress{};

  for (unsigned event = 0; event != WHEEL_EVENTS; ++event) {
    take(scrollMixedDocument(*f.scene, f.node, ROWS_PER_EVENT));
    // A new input can arrive before the previous worker delivery is dispatched.
    f.pump();
    visibleProgress =
      std::max(visibleProgress, take(mixedDocumentViewStatus(f.app->tree(), f.node)).firstRow.value_or(0));
    f.executor.runOne();
  }

  CHECK(visibleProgress > 0);
  f.settle(512);
  const auto status = take(mixedDocumentViewStatus(f.app->tree(), f.node));

  CHECK_FALSE(status.error);
  CHECK_FALSE(status.preparing);
  CHECK(status.firstRow == WHEEL_EVENTS * ROWS_PER_EVENT);
}

TEST_CASE("mixed pending scroll survives interrupted work without double application") {
  std::string text;

  for (unsigned row = 0; row != 100; ++row) {
    text += "line\n";
  }

  Fixture f(false, {.maxPendingRows = 6});

  f.provider->last = text;
  f.settle();
  take(scrollMixedDocument(*f.scene, f.node, 6));
  f.pump();
  take(scrollMixedDocument(*f.scene, f.node, -6));
  take(scrollMixedDocument(*f.scene, f.node, 1));

  SUBCASE("hide and resume") {
    take(f.app->tree().setVisible(f.node, false));
    f.pump();
    f.executor.runOne();
    take(f.app->tree().setVisible(f.node, true));
  }

  SUBCASE("resize keeps logical rows") {
    ++f.size.width;
  }

  f.settle(128);
  const auto status = take(mixedDocumentViewStatus(f.app->tree(), f.node));

  CHECK_FALSE(status.error);
  CHECK_FALSE(status.preparing);
  CHECK(status.firstRow == 1);
}

TEST_CASE("mixed scroll failure retains later rows but waits for explicit retry") {
  Fixture f;

  f.settle();
  take(scrollMixedDocument(*f.scene, f.node, 1));
  f.pump();
  take(scrollMixedDocument(*f.scene, f.node, 2));
  f.provider->failed = true;
  f.executor.runOne();
  f.pump();
  REQUIRE(take(mixedDocumentViewStatus(f.app->tree(), f.node)).error == SourceError::IO_ERROR);
  const auto reads = f.provider->reads.load();

  f.settle();
  CHECK(f.provider->reads == reads);
  f.provider->failed = false;
  take(scrollMixedDocument(*f.scene, f.node, 0));
  f.settle();
  const auto status = take(mixedDocumentViewStatus(f.app->tree(), f.node));

  CHECK_FALSE(status.error);
  CHECK_FALSE(status.preparing);
  CHECK(status.firstRow == 3);
}

TEST_CASE("mixed worker batches retain a finite quantum bound") {
  CHECK(MixedDocumentViewConfig{}.workerQuanta == 1);
  CHECK_THROWS_AS((MixedDocumentView({}, {.workerQuanta = 0})), std::invalid_argument);

  std::string text(100000, 'a');

  for (const auto quanta : std::array<std::uint8_t, 3>{1, 4, 16}) {
    CAPTURE(quanta);
    Fixture f(false, {.workBytes = 512, .workerQuanta = quanta});
    f.provider->first = text;
    take(revealMixedDocument(*f.scene, f.node, {f.source->resource(), 1, MixedTextPosition{{1, 1}, 90000}}));
    f.pump();
    REQUIRE(f.executor.job);
    f.executor.runOne();
    take(f.app->scheduler().dispatch());
    take(f.scene->afterDispatch(*f.app));

    // At this quantum each bounded source load costs more than half the allowance.
    CHECK(f.provider->reads > 0);
    CHECK(f.provider->reads <= quanta);
    CHECK_FALSE(f.frame());
    CHECK_FALSE(take(mixedDocumentViewStatus(f.app->tree(), f.node)).error);
    REQUIRE(f.executor.job);
  }
}

TEST_CASE("mixed worker batches reduce delivery handoffs without changing the frame") {
  std::string text(4000, 'a');
  const auto collect = [&](std::uint8_t quanta) {
    Fixture f(false, {.workBytes = 1024, .workerQuanta = quanta});
    f.provider->first = text;
    take(revealMixedDocument(*f.scene, f.node, {f.source->resource(), 1, MixedTextPosition{{1, 1}, 512}}));
    unsigned jobs{};

    for (unsigned turn = 0; turn < 256; ++turn) {
      f.pump();

      if (f.executor.job) {
        f.executor.runOne();
        ++jobs;
      } else if (f.frame() && !take(mixedDocumentViewStatus(f.app->tree(), f.node)).preparing) {
        break;
      }
    }

    REQUIRE(f.frame());
    REQUIRE_FALSE(take(mixedDocumentViewStatus(f.app->tree(), f.node)).preparing);
    REQUIRE(f.frame()->firstAnchor);
    CHECK(std::get<MixedTextPosition>(f.frame()->firstAnchor->position).byteOffset == 512);
    std::string rendered;

    for (const auto &row : f.frame()->rows) {
      if (const auto *line = std::get_if<detail::MixedProjectionTextRow>(&row)) {
        rendered += line->text.bytes();
      }
    }

    return std::pair(jobs, std::move(rendered));
  };

  const auto single = collect(1);
  const auto batched = collect(16);
  CHECK(single.first > 1);
  CHECK(batched.first < single.first);
  CHECK(batched.second == single.second);
}

TEST_CASE("mixed worker batches stop on provider failure and cancellation") {
  Fixture f(false, {.workBytes = 512, .workerQuanta = 16});
  bool cancelled{};

  SUBCASE("failure is published once") {
    f.provider->failed = true;
  }

  SUBCASE("cancel during a source read prevents subsequent quanta") {
    cancelled = true;
  }

  f.pump();
  REQUIRE(f.executor.job);

  if (cancelled) {
    const std::weak_ptr<BackgroundJob> running = f.executor.job;
    f.provider->onRead = [running] {
      if (const auto job = running.lock()) {
        job->requestStop();
      }
    };
  }

  f.executor.runOne();
  CHECK(f.provider->reads == 1);
  take(f.app->scheduler().dispatch());
  take(f.scene->afterDispatch(*f.app));

  if (!cancelled) {
    f.pump();
    CHECK(take(mixedDocumentViewStatus(f.app->tree(), f.node)).error == SourceError::IO_ERROR);
    CHECK_FALSE(f.executor.job);
  }
}

TEST_CASE("mixed MORE continues through service without another layout or frame") {
  std::string text(4000, 'a');
  Fixture f(false, {.workBytes = 1024});

  f.settle();
  const auto committed = f.frame();

  REQUIRE(committed);
  f.provider->last = text;
  take(revealMixedDocument(*f.scene, f.node, {f.source->resource(), 1, MixedTextPosition{{3, 1}, 512}}));
  f.pump();
  REQUIRE(f.executor.job);
  f.executor.runOne();
  take(f.app->scheduler().dispatch());
  take(f.scene->afterDispatch(*f.app));

  // No layout/frame becomes eligible here: MORE must use the already qualified immutable context.
  REQUIRE(f.executor.job);
  CHECK(f.frame() == committed);

  unsigned continuations = 1;

  while (f.executor.job && continuations < 128) {
    f.executor.runOne();
    take(f.app->scheduler().dispatch());
    take(f.scene->afterDispatch(*f.app));
    CHECK(f.frame() == committed);
    ++continuations;
  }

  CHECK(continuations > 1);
  REQUIRE(continuations < 128);
  CHECK_FALSE(take(mixedDocumentViewStatus(f.app->tree(), f.node)).error);
  CHECK(take(mixedDocumentViewStatus(f.app->tree(), f.node)).preparing);
  f.pump();
  REQUIRE(f.frame());
  CHECK(f.frame() != committed);
  CHECK_FALSE(take(mixedDocumentViewStatus(f.app->tree(), f.node)).preparing);
  const auto reads = f.provider->reads.load();

  for (unsigned idle = 0; idle != 5; ++idle) {
    take(f.app->scheduler().dispatch());
    take(f.scene->afterDispatch(*f.app));
    CHECK_FALSE(f.executor.job);
  }

  CHECK(f.provider->reads == reads);
}

TEST_CASE("mixed service continuation rejects a superseded or unqualified context") {
  std::string text(4000, 'a');
  Fixture f(true, {.workBytes = 1024});

  f.settle();
  const auto committed = f.frame();

  REQUIRE(committed);
  f.provider->last = text;
  take(revealMixedDocument(*f.scene, f.node, {f.source->resource(), 1, MixedTextPosition{{3, 1}, 512}}));
  f.pump();
  f.executor.runOne();
  const auto submissions = f.executor.submissions;
  bool removed{};
  bool hidden{};
  std::shared_ptr<MixedDocumentSource> replacement;

  SUBCASE("Home supersedes MORE before delivery") {
    f.input(KeyEvent{.key = InputKey::HOME});
  }

  SUBCASE("End supersedes MORE before delivery") {
    f.input(KeyEvent{.key = InputKey::END});
  }

  SUBCASE("another reveal supersedes MORE before delivery") {
    take(revealMixedDocument(*f.scene, f.node, {f.source->resource(), 1, MixedTextPosition{{3, 1}, 0}}));
  }

  SUBCASE("source replacement supersedes MORE before delivery") {
    auto provider = std::make_shared<Provider>(f.budget, f.provider->image);

    replacement = take(MixedDocumentSource::create(provider, f.budget));
    take(setMixedDocumentModel(*f.scene, f.node, replacement));
  }

  SUBCASE("data revision supersedes MORE before delivery") {
    f.provider->dataRevision = 2;
    take(setMixedDocumentModel(*f.scene, f.node, f.source, 2));
  }

  SUBCASE("hidden before delivery") {
    hidden = true;
    take(f.app->tree().setVisible(f.node, false));
  }

  SUBCASE("removed before delivery") {
    removed = true;
    take(f.scene->remove(f.node));
  }

  SUBCASE("layout invalidation revokes the final geometry proof") {
    take(f.app->tree().invalidate(f.app->root(), Invalidation::LAYOUT));
  }

  SUBCASE("a pending resize revokes the old viewport") {
    f.size.width += 4;
    take(f.app->tree().invalidate(f.app->root(), Invalidation::LAYOUT));
  }

  f.service();
  CHECK_FALSE(f.executor.job);
  CHECK(f.executor.submissions == submissions);

  if (removed) {
    CHECK_FALSE(mixedDocumentViewStatus(f.app->tree(), f.node));
    CHECK_FALSE(committed->rows.empty());
    return;
  }

  CHECK(f.frame() == committed);
  f.settle(512);

  if (hidden) {
    CHECK(f.frame() == committed);
    const auto reads = f.provider->reads.load();

    f.service();
    CHECK(f.provider->reads == reads);
    take(f.app->tree().setVisible(f.node, true));
    f.settle(512);
  }

  REQUIRE(f.frame());
  CHECK_FALSE(take(mixedDocumentViewStatus(f.app->tree(), f.node)).error);
  CHECK_FALSE(take(mixedDocumentViewStatus(f.app->tree(), f.node)).preparing);
  CHECK(f.frame()->intent.viewport.width == f.size.width - 1);
  CHECK(f.frame()->intent.request.revision.dataRevision == f.provider->dataRevision);

  if (replacement) {
    CHECK(f.frame()->intent.request.resource == replacement->resource());
  }
}

TEST_CASE("mixed MORE admission remains bounded under quota and executor backpressure") {
  std::string text(4000, 'a');
  Fixture f(false, {.workBytes = 1024});

  f.settle();
  const auto committed = f.frame();

  f.provider->last = text;
  take(revealMixedDocument(*f.scene, f.node, {f.source->resource(), 1, MixedTextPosition{{3, 1}, 512}}));
  f.pump();
  f.executor.runOne();

  SUBCASE("completed job credit retires before reserving its continuation") {
    auto blocker = take(f.budget->reserve({f.budget->options().maxBytes - f.budget->usage().bytes, 0, 0, 0}));

    f.service();
    CHECK(f.executor.job);
    CHECK(f.frame() == committed);
  }

  SUBCASE("retained continuation retries only after capacity changes") {
    f.executor.blocked = true;
    f.service();
    CHECK_FALSE(f.executor.job);
    const auto attempts = f.executor.attempts;

    for (unsigned idle = 0; idle != 5; ++idle) {
      f.service();
    }

    CHECK(f.executor.attempts == attempts);
    f.executor.blocked = false;
    ++f.executor.epoch;
    f.service();
    CHECK(f.executor.job);
  }

  SUBCASE("retained continuation cannot start after being superseded") {
    f.executor.blocked = true;
    f.service();
    CHECK_FALSE(f.executor.job);
    f.input(KeyEvent{.key = InputKey::HOME});
    f.executor.blocked = false;
    ++f.executor.epoch;
    f.service();
    CHECK_FALSE(f.executor.job);
  }

  f.settle(512);
  CHECK_FALSE(take(mixedDocumentViewStatus(f.app->tree(), f.node)).error);
  CHECK_FALSE(take(mixedDocumentViewStatus(f.app->tree(), f.node)).preparing);
}

TEST_CASE("mixed MORE service preserves the active scroll cap and reversal") {
  std::string text(4000, 'a');
  Fixture f(false, {.workBytes = 1024, .maxPendingRows = 6});

  f.provider->last = text;
  f.provider->contextEnabled = true;
  take(revealMixedDocument(*f.scene, f.node, {f.source->resource(), 1, MixedTextPosition{{3, 1}, 512}}));
  f.settle(512);
  REQUIRE(f.frame());
  const auto committed = f.frame();

  take(scrollMixedDocument(*f.scene, f.node, 3));
  f.pump();
  f.executor.runOne();
  take(scrollMixedDocument(*f.scene, f.node, 6));
  unsigned expected = 6;
  bool reversal{};

  SUBCASE("active rows count toward the total cap") {
  }

  SUBCASE("reversal supersedes the incompatible active batch") {
    reversal = true;
    expected = 1;
    take(scrollMixedDocument(*f.scene, f.node, -5));
  }

  f.service();
  CHECK(static_cast<bool>(f.executor.job) == !reversal);
  CHECK(f.frame() == committed);
  f.settle(512);
  const auto status = take(mixedDocumentViewStatus(f.app->tree(), f.node));

  REQUIRE_FALSE(status.error);
  CHECK_FALSE(status.preparing);
  REQUIRE(status.anchor);
  CHECK(std::get<MixedTextPosition>(status.anchor->position).byteOffset == 512 + expected * 8);
}

TEST_CASE("mixed service continuation reports provider failure only through qualified layout") {
  std::string text(4000, 'a');
  Fixture f(false, {.workBytes = 1024});

  f.settle();
  const auto committed = f.frame();

  f.provider->last = text;
  take(revealMixedDocument(*f.scene, f.node, {f.source->resource(), 1, MixedTextPosition{{3, 1}, 512}}));
  f.pump();
  f.executor.runOne();
  f.service();
  REQUIRE(f.executor.job);
  f.provider->failed = true;

  for (unsigned turn = 0; f.executor.job && turn != 128; ++turn) {
    f.executor.runOne();
    f.service();
  }

  CHECK_FALSE(f.executor.job);
  CHECK(f.frame() == committed);
  CHECK_FALSE(take(mixedDocumentViewStatus(f.app->tree(), f.node)).error);
  f.pump();
  CHECK(take(mixedDocumentViewStatus(f.app->tree(), f.node)).error == SourceError::IO_ERROR);
  CHECK(f.frame() == committed);
}

TEST_CASE("genuine EOF reveal establishes one viewport base before queued wheel packets") {
  std::string prefix;

  for (unsigned row = 0; row != 100; ++row) {
    prefix += "line\n";
  }

  Fixture serial(false, {.workBytes = 1024});
  Fixture queued(false, {.workBytes = 1024});
  const auto reveal = [&](Fixture &f) {
    f.size = {9, 8};
    f.provider->first = prefix;
    f.provider->last = "x";
    f.provider->contextEnabled = true;
    f.settle(512);
    take(revealMixedDocument(*f.scene, f.node, {f.source->resource(), 1, MixedTextPosition{{3, 1}, 1}}));
  };

  reveal(serial);
  serial.settle(512);
  REQUIRE(serial.frame());
  REQUIRE(serial.frame()->rows.size() == 7);

  reveal(queued);
  unsigned sent{};
  unsigned expectedPackets = 20;

  SUBCASE("twenty packets before the first reveal job") {
  }

  SUBCASE("one packet captured before the other nineteen") {
    take(scrollMixedDocument(*queued.scene, queued.node, -3));
    sent = 1;
    queued.pump();
    queued.executor.runOne();
  }

  SUBCASE("twenty packets while the initial reveal is pending") {
    queued.pump();
    queued.executor.runOne();
  }

  SUBCASE("twenty packets after the revealed base commits") {
    queued.settle(512);
  }

  SUBCASE("zero reversal while the reveal batch contains no relative rows") {
    queued.pump();
    queued.executor.runOne();
    take(scrollMixedDocument(*queued.scene, queued.node, -3));
    take(scrollMixedDocument(*queued.scene, queued.node, 3));
    sent = 20;
    expectedPackets = 0;
  }

  SUBCASE("nonzero reversal while the reveal batch contains no relative rows") {
    queued.pump();
    queued.executor.runOne();
    take(scrollMixedDocument(*queued.scene, queued.node, -6));
    take(scrollMixedDocument(*queued.scene, queued.node, 3));
    sent = 20;
    expectedPackets = 1;
  }

  SUBCASE("a new reveal revokes the old zero-row batch and pending movement") {
    queued.pump();
    queued.executor.runOne();
    take(scrollMixedDocument(*queued.scene, queued.node, -3));
    take(revealMixedDocument(*queued.scene, queued.node, {queued.source->resource(), 1, MixedTextPosition{{3, 1}, 1}}));
    sent = 20;
    expectedPackets = 0;
  }

  for (unsigned packet = sent; packet != 20; ++packet) {
    take(scrollMixedDocument(*queued.scene, queued.node, -3));
  }

  for (unsigned packet = 0; packet != expectedPackets; ++packet) {
    take(scrollMixedDocument(*serial.scene, serial.node, -3));
    serial.settle(512);
  }

  queued.settle(512);
  const auto reference = take(mixedDocumentViewStatus(serial.app->tree(), serial.node));
  const auto actual = take(mixedDocumentViewStatus(queued.app->tree(), queued.node));

  REQUIRE(reference.anchor);
  REQUIRE(actual.anchor);
  CHECK_FALSE(actual.error);
  CHECK_FALSE(actual.preparing);
  CHECK(actual.anchor->position == reference.anchor->position);
  take(queued.app->tree().read(queued.node, [&](const MixedDocumentView &view) {
    CHECK(detail::MixedViewAccess::state(view).rows == 0);
  }));
}

TEST_CASE("mixed cold scoped scroll preserves exact rows and pending deltas across worker interruption") {
  std::string prefix;

  for (unsigned index = 0; index != 2000; ++index) {
    prefix += "prefix\n";
  }

  Fixture f(false, {.workBytes = 1024, .maxPendingRows = 6});

  f.provider->first = prefix;
  f.provider->last = "zero\none\ntwo\nthree\nfour\nfive\nsix\nseven\neight\nnine\n";
  f.provider->contextEnabled = true;
  const MixedAnchor mark{f.source->resource(), 1, MixedTextPosition{{3, 1}, 0}};

  take(revealMixedDocument(*f.scene, f.node, mark));
  f.settle(128);
  REQUIRE(f.frame());
  const auto old = f.frame();
  f.provider->reads = 0;
  std::int64_t delta = 3;

  SUBCASE("forward outstanding movement includes its active batch") {
    take(scrollMixedDocument(*f.scene, f.node, 3));
    f.pump();
    take(scrollMixedDocument(*f.scene, f.node, 6));
    take(scrollMixedDocument(*f.scene, f.node, -3));
  }

  SUBCASE("backward crosses into an image without replaying the prefix") {
    delta = -3;
    take(scrollMixedDocument(*f.scene, f.node, delta));
  }

  SUBCASE("hidden cancellation retains the full outstanding movement") {
    take(scrollMixedDocument(*f.scene, f.node, delta));
    f.pump();
    take(f.app->tree().setVisible(f.node, false));
    f.pump();
    f.executor.runOne();
    take(f.app->tree().setVisible(f.node, true));
  }

  SUBCASE("provider failure keeps the old frame and explicit retry applies the delta once") {
    take(scrollMixedDocument(*f.scene, f.node, delta));
    f.provider->failed = true;
    f.settle();
    REQUIRE(take(mixedDocumentViewStatus(f.app->tree(), f.node)).error == SourceError::IO_ERROR);
    CHECK(f.frame() == old);
    f.provider->failed = false;
    take(scrollMixedDocument(*f.scene, f.node, 0));
  }

  f.settle(128);
  const auto status = take(mixedDocumentViewStatus(f.app->tree(), f.node));

  REQUIRE_FALSE(status.error);
  CHECK_FALSE(status.preparing);
  REQUIRE(f.frame());
  CHECK_FALSE(status.firstRow);
  CHECK(f.provider->reads < 16);
  REQUIRE_FALSE(f.frame()->rowOrigins.empty());

  if (delta > 0) {
    CHECK(std::get<MixedTextPosition>(f.frame()->rowOrigins.front().blockStart.position) ==
          MixedTextPosition{{3, 1}, 0});
    CHECK(f.frame()->rowOrigins.front().rowWithinBlock == 3);
  } else {
    CHECK(std::get<MixedImagePosition>(f.frame()->rowOrigins.front().blockStart.position) ==
          MixedImagePosition{{2, 1}, 0});
    const auto &image = std::get<detail::MixedProjectionImageRow>(f.frame()->rows.front());

    CHECK(image.rowWithinImage + 3 == image.totalRows);
  }
}

TEST_CASE_TEMPLATE("mixed scroll cap includes the active batch and permits reversal", Quantum,
                   std::integral_constant<std::uint8_t, 1>, std::integral_constant<std::uint8_t, 16>) {
  Fixture f(false, {.maxPendingRows = 6, .workerQuanta = Quantum::value});

  f.settle();
  take(scrollMixedDocument(*f.scene, f.node, 3));
  f.pump();
  take(scrollMixedDocument(*f.scene, f.node, 6));
  std::uint64_t expected = 6;

  SUBCASE("saturated forward movement") {
  }

  SUBCASE("reverse the saturated target before completion") {
    take(scrollMixedDocument(*f.scene, f.node, -5));
    expected = 1;
  }

  f.settle();
  CHECK(take(mixedDocumentViewStatus(f.app->tree(), f.node)).firstRow == expected);
}

TEST_CASE_TEMPLATE("mixed absolute navigation supersedes old work before later relative input", Quantum,
                   std::integral_constant<std::uint8_t, 1>, std::integral_constant<std::uint8_t, 16>) {
  std::string text;

  for (unsigned row = 0; row != 100; ++row) {
    text += "line\n";
  }

  Fixture f(false, {.workerQuanta = Quantum::value});
  Fixture reference;

  f.provider->last = reference.provider->last = text;
  f.settle();
  reference.settle();
  take(scrollMixedDocument(*f.scene, f.node, 4));
  f.pump();

  std::int64_t rows = 3;

  SUBCASE("Home") {
    f.input(KeyEvent{.key = InputKey::HOME});
    reference.input(KeyEvent{.key = InputKey::HOME});
  }

  SUBCASE("End") {
    f.input(KeyEvent{.key = InputKey::END});
    reference.input(KeyEvent{.key = InputKey::END});
    rows = -3;
  }

  SUBCASE("typed reveal") {
    take(revealMixedDocument(*f.scene, f.node, {f.source->resource(), 1, MixedTextPosition{{3, 1}, 0}}));
    take(revealMixedDocument(*reference.scene, reference.node,
                             {reference.source->resource(), 1, MixedTextPosition{{3, 1}, 0}}));
  }

  SUBCASE("source replacement") {
    auto replacement = std::make_shared<Provider>(f.budget, f.provider->image);

    replacement->last = text;
    take(setMixedDocumentModel(*f.scene, f.node, take(MixedDocumentSource::create(replacement, f.budget))));
  }

  reference.settle(128);
  take(scrollMixedDocument(*reference.scene, reference.node, rows));
  reference.settle(128);
  take(scrollMixedDocument(*f.scene, f.node, rows));
  f.settle(128);
  const auto actual = take(mixedDocumentViewStatus(f.app->tree(), f.node));
  const auto expected = take(mixedDocumentViewStatus(reference.app->tree(), reference.node));

  CHECK_FALSE(actual.error);
  CHECK_FALSE(actual.preparing);
  REQUIRE(actual.anchor);
  REQUIRE(expected.anchor);
  CHECK(actual.anchor->position == expected.anchor->position);
}

TEST_CASE("mixed text position survives a presentation revision and queued scroll") {
  Fixture f(true);
  f.provider->last = "line0\nline1\nline2\nline3\nline4\nline5\nline6\n";
  f.settle();
  const MixedAnchor mark{f.source->resource(), 1, MixedTextPosition{{3, 1}, 6}};
  take(revealMixedDocument(*f.scene, f.node, mark));
  f.settle();
  CHECK(take(mixedDocumentViewStatus(f.app->tree(), f.node)).anchor == mark);

  f.provider->dataRevision = 2;
  take(setMixedDocumentModel(*f.scene, f.node, f.source, 2));
  take(scrollMixedDocument(*f.scene, f.node, 1));
  f.settle();
  const auto after = take(mixedDocumentViewStatus(f.app->tree(), f.node)).anchor;
  REQUIRE(after);
  CHECK(after->revision == 2);
  REQUIRE(std::holds_alternative<MixedTextPosition>(after->position));
  CHECK(std::get<MixedTextPosition>(after->position) == MixedTextPosition{{3, 1}, 12});
}

TEST_CASE("mixed layout demand retires with its view") {
  Fixture f;
  REQUIRE(f.scene->usesPreparedLayout());
  REQUIRE(f.scene->usesGeometrySnapshot());
  take(f.scene->remove(f.node));
  CHECK_FALSE(f.scene->usesPreparedLayout());
  CHECK_FALSE(f.scene->usesGeometrySnapshot());
}

TEST_CASE("mixed view arrows step inside a tall image in both directions") {
  Fixture f;
  f.settle();
  take(scrollMixedDocument(*f.scene, f.node, 1));
  f.settle();
  auto start = take(mixedDocumentViewStatus(f.app->tree(), f.node));
  REQUIRE(start.anchor);
  REQUIRE(std::holds_alternative<MixedImagePosition>(start.anchor->position));
  CHECK(std::get<MixedImagePosition>(start.anchor->position).fraction == 0);
  f.input(KeyEvent{.key = InputKey::DOWN});
  f.settle();
  auto next = take(mixedDocumentViewStatus(f.app->tree(), f.node));
  REQUIRE(next.anchor);
  INFO("start row=", start.firstRow.value_or(9999), " next row=", next.firstRow.value_or(9999),
       " error=", next.error ? static_cast<int>(*next.error) : -1);
  CHECK(std::get<MixedImagePosition>(next.anchor->position).fraction > 0);
  f.input(KeyEvent{.key = InputKey::UP});
  f.settle();
  CHECK(take(mixedDocumentViewStatus(f.app->tree(), f.node)).anchor == start.anchor);
}

TEST_CASE("failed mixed view preparation keeps the last good owning frame and does not spin") {
  Fixture f;
  f.settle();
  auto old = f.frame();
  REQUIRE(old);
  f.provider->failed = true;
  take(scrollMixedDocument(*f.scene, f.node, 1));
  f.settle();
  CHECK(f.frame() == old);
  CHECK(take(mixedDocumentViewStatus(f.app->tree(), f.node)).error == SourceError::IO_ERROR);
  const auto reads = f.provider->reads.load();
  f.settle();
  CHECK(f.provider->reads == reads);
  f.provider->failed = false;
  take(scrollMixedDocument(*f.scene, f.node, 0));
  f.settle();
  CHECK_FALSE(take(mixedDocumentViewStatus(f.app->tree(), f.node)).error);
}

TEST_CASE("initial mixed preparation error has a caption and one managed diagnostic") {
  Fixture f;
  unsigned reports{};
  take(f.scene->onError([&](const ManagedDiagnostic &diagnostic) {
    CHECK(diagnostic.error.source == SourceError::IO_ERROR);
    ++reports;
  }));
  f.provider->failed = true;
  f.settle();
  CHECK_FALSE(f.frame());
  CHECK(reports == 1);
  Capture capture(*f.app->rasterGeometry());
  take(f.app->tree().frame([&] {
    take(f.app->tree().paint(f.node, capture));
  }));
  CHECK(std::find(capture.text.begin(), capture.text.end(), "Unable to prepare document.") != capture.text.end());
  f.settle();
  CHECK(reports == 1);
  take(f.scene->onError({}));
}

TEST_CASE("mixed view participates in Tab and Shift Tab focus traversal") {
  Fixture f;
  auto button = f.other.node();
  f.settle();
  CHECK(take(f.app->router().focused()) == Node<Widget>(f.node));
  f.input(KeyEvent{.key = InputKey::TAB});
  CHECK(take(f.app->router().focused()) == Node<Widget>(button));
  f.input(KeyEvent{.key = InputKey::TAB, .modifiers = {.shift = true}});
  CHECK(take(f.app->router().focused()) == Node<Widget>(f.node));
}

TEST_CASE("late mixed completion cannot replace a newly bound source") {
  Fixture f;
  f.settle();
  auto old = f.frame();
  take(scrollMixedDocument(*f.scene, f.node, 1));
  f.pump();
  f.executor.runOne();
  auto other = std::make_shared<Provider>(f.budget, f.provider->image);
  other->first = "new book\n";
  auto replacement = take(MixedDocumentSource::create(other, f.budget));
  take(setMixedDocumentModel(*f.scene, f.node, replacement));
  f.pump();
  CHECK(f.frame() == old);
  f.settle();
  REQUIRE(f.frame());
  CHECK(f.frame()->intent.request.resource == replacement->resource());
  CHECK(f.frame()->intent.request.resource != old->intent.request.resource);
}

TEST_CASE_TEMPLATE("a queued mixed completion is revalidated after hide or resize before commit", Quantum,
                   std::integral_constant<std::uint8_t, 1>, std::integral_constant<std::uint8_t, 16>) {
  Fixture f(false, {.workerQuanta = Quantum::value});
  f.settle();
  auto old = f.frame();
  REQUIRE(old);
  take(scrollMixedDocument(*f.scene, f.node, 1));
  f.pump();
  f.executor.runOne();

  SUBCASE("hidden before scheduler dispatch") {
    take(f.app->tree().setVisible(f.node, false));
    f.pump();
    CHECK(f.frame() == old);
  }

  SUBCASE("resized before scheduler dispatch") {
    f.size.width += 4;
    f.pump();
    CHECK(f.frame() == old);
    f.settle();
    REQUIRE(f.frame());
    CHECK(f.frame()->intent.viewport.width == f.size.width - 1);
  }

  SUBCASE("shrunk to focus gutter only") {
    f.size.width = 1;
    f.pump();
    CHECK(f.frame() == old);
    CHECK_FALSE(take(mixedDocumentViewStatus(f.app->tree(), f.node)).preparing);
    take(f.app->tree().consumeFrameRequest());
    take(f.scene->afterDispatch(*f.app));
    CHECK(take(f.app->tree().consumeFrameRequest()) != Invalidation::LAYOUT);
  }
}

TEST_CASE("hidden and removed mixed views retire owned jobs without source work in paint") {
  Fixture f;
  f.pump();
  take(f.app->tree().setVisible(f.node, false));
  f.pump();
  f.executor.runOne();
  f.settle();
  CHECK_FALSE(f.frame());
  take(f.app->tree().setVisible(f.node, true));
  f.settle();
  auto retained = f.frame();
  REQUIRE(retained);
  take(f.scene->remove(f.node));
  f.executor.runOne();
  take(f.app->scheduler().dispatch());
  CHECK(retained->rows.size() > 0);
  CHECK_FALSE(mixedDocumentViewStatus(f.app->tree(), f.node));
}

TEST_CASE("mixed view reflow retains a logical image anchor and rejects a deleted reveal") {
  Fixture f;
  f.settle();
  take(scrollMixedDocument(*f.scene, f.node, 4));
  f.settle();
  auto before = take(mixedDocumentViewStatus(f.app->tree(), f.node));
  REQUIRE(before.anchor);
  REQUIRE(std::holds_alternative<MixedImagePosition>(before.anchor->position));
  f.size.width = 13;
  f.settle();
  auto after = take(mixedDocumentViewStatus(f.app->tree(), f.node));
  REQUIRE(after.anchor);
  CHECK(std::get<MixedImagePosition>(after.anchor->position).block ==
        std::get<MixedImagePosition>(before.anchor->position).block);
  auto old = f.frame();
  MixedAnchor deleted{f.source->resource(), 1, MixedTextPosition{{99, 1}, 0}};
  take(revealMixedDocument(*f.scene, f.node, deleted));
  f.settle();
  CHECK(f.frame() == old);
  CHECK(take(mixedDocumentViewStatus(f.app->tree(), f.node)).error == SourceError::ROW_NOT_FOUND);
}

TEST_CASE("mixed model frame retirement is explicit during blocked presentation replacement") {
  Fixture f(true);
  const CellStyle dark{RgbColor{224, 225, 226}, RgbColor{2, 3, 4}};
  const CellStyle light{RgbColor{12, 13, 14}, RgbColor{240, 241, 242}};

  f.size.height = 24;
  f.provider->explicitStyle = dark;
  f.provider->linkResource = f.source->resource();
  f.settle();
  const auto old = f.frame();
  const auto committed = take(mixedDocumentViewStatus(f.app->tree(), f.node));

  REQUIRE(old);
  REQUIRE(committed.anchor);
  REQUIRE(committed.firstRow);
  REQUIRE(committed.finalEnd);
  REQUIRE(take(selectMixedDocumentLink(*f.scene, f.node)));
  take(f.scene->focus(f.other.node()));
  const auto focus = take(f.app->router().focused());
  Capture accepted(*f.app->rasterGeometry());

  take(f.app->tree().frame([&] {
    take(f.app->tree().paint(f.node, accepted));
  }));
  REQUIRE(accepted.images > 0);
  const auto hasStyle = [](const Capture &paint, const CellStyle &style) {
    return std::any_of(paint.textStyles.begin(), paint.textStyles.end(), [&](const CellStyle &actual) {
      return actual.foreground == style.foreground && actual.background == style.background;
    });
  };

  REQUIRE(hasStyle(accepted, dark));

  auto policy = MixedDocumentFrameRetention::PRESERVE;
  bool explicit_policy{};

  SUBCASE("existing overload preserves accepted text and images") {
  }
  SUBCASE("explicit PRESERVE keeps accepted text and images") {
    explicit_policy = true;
  }
  SUBCASE("DISCARD removes accepted text and images before replacement") {
    explicit_policy = true;
    policy = MixedDocumentFrameRetention::DISCARD;
  }

  f.executor.blocked = true;
  f.provider->dataRevision = 2;
  f.provider->explicitStyle = light;

  if (explicit_policy) {
    take(setMixedDocumentModel(*f.scene, f.node, f.source, 2, policy));
  } else {
    take(setMixedDocumentModel(*f.scene, f.node, f.source, 2));
  }

  auto pending = take(mixedDocumentViewStatus(f.app->tree(), f.node));
  const bool discard = policy == MixedDocumentFrameRetention::DISCARD;

  CHECK(f.frame() == (discard ? nullptr : old));
  CHECK(pending.anchor == (discard ? std::nullopt : committed.anchor));
  CHECK(pending.firstRow == (discard ? std::nullopt : committed.firstRow));
  CHECK(pending.finalEnd == (discard ? false : committed.finalEnd));
  take(f.app->tree().read(f.node, [&](const MixedDocumentView &view) {
    CHECK(detail::MixedViewAccess::state(view).selectedLink.has_value() == !discard);
  }));

  auto reveal = *committed.anchor;

  reveal.revision = 2;
  take(revealMixedDocument(*f.scene, f.node, reveal));
  f.pump();
  Capture waiting(*f.app->rasterGeometry());

  take(f.app->tree().frame([&] {
    take(f.app->tree().paint(f.node, waiting));
  }));
  CHECK(hasStyle(waiting, dark) == !discard);
  CHECK((waiting.images > 0) == !discard);
  CHECK(take(f.app->router().focused()) == focus);
  CHECK_FALSE(old->rows.empty());

  f.executor.blocked = false;
  ++f.executor.epoch;
  f.settle();
  REQUIRE(f.frame());
  Capture replacement(*f.app->rasterGeometry());

  take(f.app->tree().frame([&] {
    take(f.app->tree().paint(f.node, replacement));
  }));
  CHECK(hasStyle(replacement, light));
  CHECK_FALSE(hasStyle(replacement, dark));
  CHECK(take(mixedDocumentViewStatus(f.app->tree(), f.node)).anchor == reveal);
  CHECK(take(f.app->router().focused()) == focus);
}

TEST_CASE("same-revision mixed retirement rejects an already queued old completion") {
  Fixture f;

  f.settle();
  const auto old = f.frame();

  REQUIRE(old);
  take(scrollMixedDocument(*f.scene, f.node, 1));
  f.pump();
  REQUIRE(f.executor.job);
  f.executor.runOne();
  f.executor.blocked = true;
  take(setMixedDocumentModel(*f.scene, f.node, f.source, 1, MixedDocumentFrameRetention::DISCARD));
  CHECK_FALSE(f.frame());
  f.pump();
  CHECK_FALSE(f.frame());
  Capture waiting(*f.app->rasterGeometry());

  take(f.app->tree().frame([&] {
    take(f.app->tree().paint(f.node, waiting));
  }));
  CHECK(waiting.images == 0);
  CHECK(std::find(waiting.text.begin(), waiting.text.end(), "before") == waiting.text.end());
  CHECK_FALSE(old->rows.empty());
  f.executor.blocked = false;
  ++f.executor.epoch;
  f.settle();
  REQUIRE(f.frame());
  CHECK(f.frame() != old);
  CHECK(f.frame()->firstAnchor == old->firstAnchor);
}

TEST_CASE("rejected mixed retirement preserves accepted state and exhaustion diagnostic") {
  Fixture f;

  f.provider->linkResource = f.source->resource();
  f.settle();
  REQUIRE(take(selectMixedDocumentLink(*f.scene, f.node)));
  const auto old = f.frame();
  const auto before = take(mixedDocumentViewStatus(f.app->tree(), f.node));
  auto source = f.source;
  auto policy = MixedDocumentFrameRetention::DISCARD;
  std::uint64_t revision = 1;
  bool exhausted{};

  SUBCASE("invalid retention enum") {
    policy = static_cast<MixedDocumentFrameRetention>(99);
  }
  SUBCASE("null source") {
    source.reset();
  }
  SUBCASE("zero revision") {
    revision = 0;
  }
  SUBCASE("different root budget") {
    auto budget = take(SourceBudget::create({.maxBytes = 64 * 1024 * 1024}));
    auto provider = std::make_shared<Provider>(budget, f.provider->image);

    source = take(MixedDocumentSource::create(provider, budget));
  }
  SUBCASE("exhaustion retains only its existing diagnostic side effect") {
    exhausted = true;
    take(f.app->tree().edit(f.node, [](MixedDocumentView &view) {
      detail::MixedViewAccess::state(view).serial = std::numeric_limits<std::uint64_t>::max();
    }));
  }

  std::uint64_t serial{}, navigation{};

  take(f.app->tree().read(f.node, [&](const MixedDocumentView &view) {
    const auto &state = detail::MixedViewAccess::state(view);

    serial = state.serial;
    navigation = state.navigationSerial;
  }));
  const auto reads = f.provider->reads.load();
  const auto submissions = f.executor.submissions;
  const auto result = setMixedDocumentModel(*f.scene, f.node, std::move(source), revision, policy);

  REQUIRE_FALSE(result);
  CHECK(result.error().source == (exhausted ? SourceError::IDENTITY_EXHAUSTED : SourceError::INVALID_ARGUMENT));
  CHECK(f.frame() == old);
  const auto after = take(mixedDocumentViewStatus(f.app->tree(), f.node));

  CHECK(after.revision == before.revision);
  CHECK(after.anchor == before.anchor);
  CHECK(after.firstRow == before.firstRow);
  CHECK(after.finalEnd == before.finalEnd);
  CHECK(after.preparing == before.preparing);
  CHECK(after.error == (exhausted ? std::optional{SourceError::IDENTITY_EXHAUSTED} : before.error));
  take(f.app->tree().read(f.node, [&](const MixedDocumentView &view) {
    const auto &state = detail::MixedViewAccess::state(view);

    CHECK(state.serial == serial);
    CHECK(state.navigationSerial == navigation);
    CHECK(state.selectedLink.has_value());
  }));
  CHECK(f.provider->reads == reads);
  CHECK(f.executor.submissions == submissions);
}

TEST_CASE("failed mixed preparation after explicit retirement cannot revive old pixels") {
  Fixture f;

  f.settle();
  REQUIRE(f.frame());
  f.provider->failed = true;
  take(setMixedDocumentModel(*f.scene, f.node, f.source, 1, MixedDocumentFrameRetention::DISCARD));
  f.settle();
  CHECK_FALSE(f.frame());
  CHECK(take(mixedDocumentViewStatus(f.app->tree(), f.node)).error == SourceError::IO_ERROR);
  Capture failure(*f.app->rasterGeometry());

  take(f.app->tree().frame([&] {
    take(f.app->tree().paint(f.node, failure));
  }));
  CHECK(failure.images == 0);
  CHECK(std::find(failure.text.begin(), failure.text.end(), "before") == failure.text.end());
}

TEST_CASE("two reading columns paint one exact logical flow with an empty gutter") {
  MixedDocumentViewConfig config;

  config.columnCount = 2;
  config.columnGapCells = 2;
  config.minColumnCells = 2;
  Fixture f(false, config);

  f.size = {15, 5};
  f.provider->first = "r0\nr1\nr2\nr3\nr4\nr5\nr6\nr7\nr8\nr9\n";
  f.provider->format.wrap = MixedParagraphWrap::PREFORMATTED;
  f.settle();
  const auto frame = f.frame();
  const auto status = take(mixedDocumentViewStatus(f.app->tree(), f.node));

  REQUIRE(frame);
  REQUIRE(frame->rows.size() == 8);
  CHECK(frame->intent.viewport == CellSize{6, 8});
  CHECK(status.effectiveColumnCount == 2);
  CHECK(status.rowsPerColumn == 4);
  CHECK(status.visibleRowCapacity == 8);
  CHECK(status.firstRow == 0);
  const auto reads = f.provider->reads.load();
  Capture paint(*f.app->rasterGeometry());

  take(f.app->tree().frame([&] {
    take(f.app->tree().paint(f.node, paint));
  }));
  for (std::size_t row = 0; row != 8; ++row) {
    const auto text = "r" + std::to_string(row);
    const auto found = std::find(paint.text.begin(), paint.text.end(), text);

    REQUIRE(found != paint.text.end());
    const auto index = static_cast<std::size_t>(found - paint.text.begin());
    const auto column = row / 4;

    CHECK(paint.textOrigins[index] == CellPoint{1 + static_cast<int>(column) * 8, static_cast<int>(row % 4)});
    CHECK(paint.textClips[index] == *CellRect::from({1 + static_cast<int>(column) * 8, 0}, {6, 4}));
    CHECK(std::count(paint.text.begin(), paint.text.end(), text) == 1);
  }
  CHECK(f.provider->reads == reads);
  f.input(KeyEvent{.key = InputKey::PAGE_DOWN});
  f.settle();
  CHECK(take(mixedDocumentViewStatus(f.app->tree(), f.node)).firstRow == 8);
  f.input(KeyEvent{.key = InputKey::UP});
  f.settle();
  CHECK(take(mixedDocumentViewStatus(f.app->tree(), f.node)).firstRow == 7);
}

TEST_CASE("two-column continuation retains paragraph spacing and splits one owning image") {
  MixedDocumentViewConfig config;

  config.columnCount = 2;
  config.columnGapCells = 2;
  config.minColumnCells = 2;
  Fixture f(false, config);

  f.size = {15, 5};
  f.provider->first = "one";
  f.provider->format.spaceAfter = 2;
  f.settle();
  const auto frame = f.frame();

  REQUIRE(frame);
  REQUIRE(frame->rows.size() == 8);
  REQUIRE(frame->rowOrigins.size() == 8);
  CHECK(std::get<detail::MixedProjectionTextRow>(frame->rows[0]).text.bytes() == "one");
  CHECK(std::get<detail::MixedProjectionTextRow>(frame->rows[1]).text.bytes().empty());
  CHECK(std::get<detail::MixedProjectionTextRow>(frame->rows[2]).text.bytes().empty());
  CHECK(frame->rowOrigins[1].rowWithinBlock == 1);
  CHECK(frame->rowOrigins[2].rowWithinBlock == 2);
  for (std::size_t index = 3; index != 8; ++index) {
    const auto &image = std::get<detail::MixedProjectionImageRow>(frame->rows[index]);

    CHECK(image.rowWithinImage == index - 3);
    CHECK(image.image.id() == f.provider->image.id());
    CHECK(frame->rowOrigins[index].rowWithinBlock == index - 3);
  }
  Capture paint(*f.app->rasterGeometry());
  const auto reads = f.provider->reads.load();

  take(f.app->tree().frame([&] {
    take(f.app->tree().paint(f.node, paint));
  }));
  REQUIRE(paint.images == 2);
  REQUIRE(paint.cellClips.size() == 2);
  CHECK(paint.cellClips[0].origin() == CellPoint{1, 3});
  CHECK(paint.cellClips[0].size() == CellSize{6, 1});
  CHECK(paint.cellClips[1].origin() == CellPoint{9, 0});
  CHECK(paint.cellClips[1].size() == CellSize{6, 4});
  CHECK(f.provider->reads == reads);
  take(scrollMixedDocument(*f.scene, f.node, 1));
  f.settle();
  REQUIRE(f.frame());
  CHECK(f.frame()->rowOrigins.front() == frame->rowOrigins[1]);
  CHECK(f.frame()->rowOrigins[3] == frame->rowOrigins[4]);
}

TEST_CASE("requested columns survive narrow fallback and expose only accepted frame geometry") {
  MixedDocumentViewConfig config;

  config.columnCount = 2;
  config.columnGapCells = 2;
  config.minColumnCells = 4;
  Fixture f(false, config);

  f.size = {10, 5};
  f.provider->first = "r0\nr1\nr2\nr3\nr4\nr5\nr6\nr7\n";
  f.settle();
  const auto narrow = f.frame();

  REQUIRE(narrow);
  CHECK(take(mixedDocumentViewStatus(f.app->tree(), f.node)).effectiveColumnCount == 1);
  CHECK(narrow->intent.viewport == CellSize{9, 4});
  f.size.width = 11;
  f.pump();
  CHECK(f.frame() == narrow);
  CHECK(take(mixedDocumentViewStatus(f.app->tree(), f.node)).effectiveColumnCount == 1);
  f.settle();
  const auto wide = take(mixedDocumentViewStatus(f.app->tree(), f.node));

  CHECK(wide.effectiveColumnCount == 2);
  CHECK(wide.rowsPerColumn == 4);
  CHECK(wide.visibleRowCapacity == 8);
  take(f.app->tree().read(f.node, [](const MixedDocumentView &view) {
    CHECK(detail::MixedViewAccess::state(view).config.columnCount == 2);
  }));
}

TEST_CASE("column changes retain their old frame and revoke stale in-flight presentation") {
  MixedDocumentViewConfig config;

  config.columnCount = 2;
  config.minColumnCells = 2;
  Fixture f(false, config);

  f.size = {15, 5};
  f.provider->first = "r0\nr1\nr2\nr3\nr4\nr5\nr6\nr7\nr8\nr9\n";
  f.settle();
  const auto accepted = f.frame();

  REQUIRE(accepted);
  take(scrollMixedDocument(*f.scene, f.node, 1));
  f.pump();
  REQUIRE(f.executor.job);
  take(setMixedDocumentColumns(*f.scene, f.node, 1));
  CHECK(f.frame() == accepted);
  CHECK(take(mixedDocumentViewStatus(f.app->tree(), f.node)).effectiveColumnCount == 2);
  const auto invalid = setMixedDocumentColumns(*f.scene, f.node, 3);

  CHECK_FALSE(invalid);
  take(f.app->tree().read(f.node, [](const MixedDocumentView &view) {
    CHECK(detail::MixedViewAccess::state(view).config.columnCount == 1);
  }));
  Capture waiting(*f.app->rasterGeometry());

  take(f.app->tree().frame([&] {
    take(f.app->tree().paint(f.node, waiting));
  }));
  CHECK(std::find(waiting.textOrigins.begin(), waiting.textOrigins.end(), CellPoint{9, 0}) !=
        waiting.textOrigins.end());
  f.executor.runOne();
  f.settle();
  const auto status = take(mixedDocumentViewStatus(f.app->tree(), f.node));

  CHECK(status.effectiveColumnCount == 1);
  CHECK(status.visibleRowCapacity == 4);
  CHECK(status.firstRow == accepted->globalTopRow);
  CHECK(f.frame()->intent.presentation.columnCount == 1);
}

TEST_CASE("visible links retain reading order across the column boundary") {
  MixedDocumentViewConfig config;

  config.columnCount = 2;
  config.minColumnCells = 2;
  Fixture f(false, config);

  f.size = {15, 3};
  f.provider->first = "AAAAaAAAaaBBBBCCCC";
  f.provider->multipleLinks = true;
  f.provider->linkResource = f.source->resource();
  f.settle();
  REQUIRE(f.frame());
  const auto reads = f.provider->reads.load();

  for (const auto offset : {0u, 6u, 7u}) {
    f.input(KeyEvent{.key = InputKey::F6});
    const auto link = take(selectedMixedDocumentLink(f.app->tree(), f.node));

    REQUIRE(link);
    CHECK(std::get<MixedTextPosition>(link->position).byteOffset == offset);
  }
  CHECK(f.provider->reads == reads);
  Capture paint(*f.app->rasterGeometry());

  take(f.app->tree().frame([&] {
    take(f.app->tree().paint(f.node, paint));
  }));
  CHECK(std::any_of(paint.textOrigins.begin(), paint.textOrigins.end(), [](CellPoint point) {
    return point.x >= 9;
  }));
}

TEST_CASE("column configuration and physical frame capacity remain bounded") {
  SUBCASE("invalid public configuration") {
    MixedDocumentViewConfig config;

    SUBCASE("count") {
      config.columnCount = 3;
    }
    SUBCASE("negative gutter") {
      config.columnGapCells = -1;
    }
    SUBCASE("empty minimum") {
      config.minColumnCells = 0;
    }
    CHECK_THROWS_AS(MixedDocumentView({}, config), std::invalid_argument);
  }
  SUBCASE("empty gutter cells still count against actual viewport capacity") {
    MixedDocumentViewConfig config;

    config.columnCount = 2;
    config.columnGapCells = 6;
    config.minColumnCells = 2;
    config.maxFrameCells = 40;
    Fixture f(false, config);

    f.size = {15, 5};
    f.settle();
    CHECK_FALSE(f.frame());
    CHECK(take(mixedDocumentViewStatus(f.app->tree(), f.node)).error == SourceError::PAGE_TOO_LARGE);
  }
}

TEST_CASE("two-column page movement leaves a partial final spread without backfill") {
  MixedDocumentViewConfig config;

  config.columnCount = 2;
  config.minColumnCells = 2;
  Fixture f(false, config);

  // Ten text rows, nine scaled image rows, and three final text rows: 22 total.
  f.size = {15, 5};
  f.provider->first = "r0\nr1\nr2\nr3\nr4\nr5\nr6\nr7\nr8\nr9\n";
  f.provider->last = "a\nb\nc\n";
  f.settle();
  REQUIRE(f.frame());
  CHECK(f.frame()->globalTopRow == 0);
  f.input(KeyEvent{.key = InputKey::PAGE_DOWN});
  f.settle();
  CHECK(f.frame()->globalTopRow == 8);
  f.input(KeyEvent{.key = InputKey::PAGE_DOWN});
  f.settle();
  REQUIRE(f.frame());
  CHECK(f.frame()->globalTopRow == 16);
  CHECK(f.frame()->rows.size() == 6);
  CHECK(f.frame()->finalEnd);
  const auto last = f.frame();
  const auto reads = f.provider->reads.load();

  f.input(KeyEvent{.key = InputKey::PAGE_DOWN});
  f.settle();
  CHECK(f.frame() == last);
  CHECK(f.provider->reads == reads);
  f.input(KeyEvent{.key = InputKey::HOME});
  f.settle();
  f.input(KeyEvent{.key = InputKey::END});
  f.settle();
  REQUIRE(f.frame());
  CHECK(f.frame()->globalTopRow == 16);
  CHECK(f.frame()->rows.size() == 6);
  CHECK(f.frame()->finalEnd);
}

TEST_CASE("two-column queued advances stop at the first proven final spread") {
  MixedDocumentViewConfig config;

  config.columnCount = 2;
  config.minColumnCells = 2;
  Fixture f(false, config);

  f.size = {15, 5};
  f.provider->first = "r0\nr1\nr2\nr3\nr4\nr5\nr6\nr7\nr8\nr9\n";
  f.provider->last = "a\nb\nc\n";
  f.settle();
  take(scrollMixedDocument(*f.scene, f.node, config.maxPendingRows));
  for (unsigned turn = 0; turn != 24; ++turn) {
    f.pump();
    f.executor.runOne();
    REQUIRE(f.frame());
    CHECK_FALSE(f.frame()->rows.empty());
  }
  f.pump();
  CHECK(f.frame()->globalTopRow == 16);
  CHECK(f.frame()->rows.size() == 6);
  CHECK(f.frame()->finalEnd);
  CHECK_FALSE(take(mixedDocumentViewStatus(f.app->tree(), f.node)).preparing);
}

TEST_CASE("exact full final two-column frame is retained when the next step discovers EOF") {
  MixedDocumentViewConfig config;

  config.columnCount = 2;
  config.minColumnCells = 2;
  Fixture f(false, config);

  // Five text rows and nine image rows, then two final text rows: 16 total.
  f.size = {15, 5};
  f.provider->first = "r0\nr1\nr2\nr3\nr4\n";
  f.settle();
  f.input(KeyEvent{.key = InputKey::PAGE_DOWN});
  f.settle();
  REQUIRE(f.frame());
  CHECK(f.frame()->globalTopRow == 8);
  CHECK(f.frame()->rows.size() == 8);
  f.input(KeyEvent{.key = InputKey::PAGE_DOWN});
  f.settle();
  REQUIRE(f.frame());
  CHECK(f.frame()->globalTopRow == 8);
  CHECK(f.frame()->rows.size() == 8);
  CHECK(f.frame()->finalEnd);
  const auto reads = f.provider->reads.load();

  f.input(KeyEvent{.key = InputKey::PAGE_DOWN});
  f.settle();
  CHECK(f.provider->reads == reads);
}

TEST_CASE("one-column final navigation retains its last-full-viewport policy") {
  Fixture f;

  // The same 22-row flow at width six, with an eight-row physical viewport.
  f.size = {7, 9};
  f.provider->first = "r0\nr1\nr2\nr3\nr4\nr5\nr6\nr7\nr8\nr9\n";
  f.provider->last = "a\nb\nc\n";
  f.settle();
  take(scrollMixedDocument(*f.scene, f.node, 8));
  f.settle();
  CHECK(f.frame()->globalTopRow == 8);
  take(scrollMixedDocument(*f.scene, f.node, 8));
  f.settle();
  REQUIRE(f.frame());
  CHECK(f.frame()->globalTopRow == 14);
  CHECK(f.frame()->rows.size() == 8);
  // Legacy replay commits immediately when the last full viewport fills;
  // it has not re-observed the source-end marker in that accepted frame.
  CHECK_FALSE(f.frame()->finalEnd);
}

TEST_CASE("old two-column EOF does not constrain a pending Home or reveal base") {
  MixedDocumentViewConfig config;

  config.columnCount = 2;
  config.minColumnCells = 2;
  Fixture f(false, config);
  Fixture reference(false, config);

  f.size = reference.size = {15, 5};
  f.provider->first = reference.provider->first = "r0\nr1\nr2\nr3\nr4\nr5\nr6\nr7\nr8\nr9\n";
  f.provider->last = reference.provider->last = "a\nb\nc\n";
  f.settle();
  reference.settle();
  f.input(KeyEvent{.key = InputKey::END});
  f.settle();
  REQUIRE(f.frame());
  REQUIRE(f.frame()->finalEnd);
  REQUIRE(f.frame()->globalTopRow == 16);
  bool reveal{};
  bool page{};

  SUBCASE("Home followed by Down before commit") {
  }
  SUBCASE("Home followed by PageDown before commit") {
    page = true;
  }
  SUBCASE("reveal followed by Down before commit") {
    reveal = true;
  }
  SUBCASE("reveal followed by PageDown before commit") {
    reveal = true;
    page = true;
  }
  const auto absolute = [&](Fixture &fixture) {
    if (reveal) {
      take(revealMixedDocument(*fixture.scene, fixture.node,
                               {fixture.source->resource(), 1, MixedTextPosition{{1, 1}, 0}}));
    } else {
      fixture.input(KeyEvent{.key = InputKey::HOME});
    }
  };

  absolute(reference);
  reference.settle();
  reference.input(KeyEvent{.key = page ? InputKey::PAGE_DOWN : InputKey::DOWN});
  reference.settle();
  absolute(f);
  f.input(KeyEvent{.key = page ? InputKey::PAGE_DOWN : InputKey::DOWN});
  take(f.app->tree().read(f.node, [&](const MixedDocumentView &view) {
    const auto &state = detail::MixedViewAccess::state(view);

    CHECK(state.rows == (page ? 8 : 1));
    CHECK(state.frameNavigationSerial != state.navigationSerial);
  }));
  f.settle(64);
  const auto actual = take(mixedDocumentViewStatus(f.app->tree(), f.node));
  const auto expected = take(mixedDocumentViewStatus(reference.app->tree(), reference.node));

  REQUIRE(actual.anchor);
  REQUIRE(expected.anchor);
  CHECK_FALSE(actual.error);
  CHECK_FALSE(actual.preparing);
  CHECK(actual.anchor->position == expected.anchor->position);
}

TEST_CASE("two-column EOF zero-delta retry recovers an interrupted backward movement") {
  MixedDocumentViewConfig config;

  config.columnCount = 2;
  config.minColumnCells = 2;
  Fixture f(false, config);

  f.size = {15, 5};
  f.provider->first = "r0\nr1\nr2\nr3\nr4\nr5\nr6\nr7\nr8\nr9\n";
  f.provider->last = "a\nb\nc\n";
  f.settle();
  f.input(KeyEvent{.key = InputKey::END});
  f.settle();
  const auto accepted = f.frame();

  REQUIRE(accepted);
  REQUIRE(accepted->finalEnd);
  f.provider->failed = true;
  take(scrollMixedDocument(*f.scene, f.node, -1));
  f.settle();
  REQUIRE(take(mixedDocumentViewStatus(f.app->tree(), f.node)).error == SourceError::IO_ERROR);
  CHECK(f.frame() == accepted);
  const auto reads = f.provider->reads.load();
  std::uint64_t failedSerial{};

  take(f.app->tree().read(f.node, [&](const MixedDocumentView &view) {
    const auto &state = detail::MixedViewAccess::state(view);

    failedSerial = state.serial;
    CHECK(state.rows == -1);
  }));
  f.settle();
  CHECK(f.provider->reads == reads);
  f.provider->failed = false;
  take(scrollMixedDocument(*f.scene, f.node, 0));
  take(f.app->tree().read(f.node, [&](const MixedDocumentView &view) {
    CHECK(detail::MixedViewAccess::state(view).serial > failedSerial);
  }));
  f.settle(64);
  const auto status = take(mixedDocumentViewStatus(f.app->tree(), f.node));

  CHECK_FALSE(status.error);
  CHECK_FALSE(status.preparing);
  CHECK(status.firstRow == 15);
  REQUIRE(f.frame());
  CHECK(f.frame()->rows.size() == 7);
  CHECK(f.frame()->finalEnd);
}

TEST_CASE("retained two-column EOF does not discard movement after a column-layout change") {
  MixedDocumentViewConfig config;

  config.columnCount = 2;
  config.minColumnCells = 2;
  Fixture f(false, config);

  f.size = {15, 5};
  f.provider->first = "r0\nr1\nr2\nr3\nr4\nr5\nr6\nr7\nr8\nr9\n";
  f.provider->last = "a\nb\nc\n";
  f.settle();
  f.input(KeyEvent{.key = InputKey::END});
  f.settle();
  REQUIRE(f.frame()->finalEnd);
  take(setMixedDocumentColumns(*f.scene, f.node, 1));
  take(scrollMixedDocument(*f.scene, f.node, 1));
  take(f.app->tree().read(f.node, [](const MixedDocumentView &view) {
    const auto &state = detail::MixedViewAccess::state(view);

    CHECK(state.rows == 1);
    CHECK(state.frameNavigationSerial != state.navigationSerial);
  }));
  f.settle(64);
  const auto status = take(mixedDocumentViewStatus(f.app->tree(), f.node));

  CHECK_FALSE(status.error);
  CHECK_FALSE(status.preparing);
  CHECK(status.effectiveColumnCount == 1);
}

TEST_CASE("old two-column EOF does not constrain a pending resized projection") {
  MixedDocumentViewConfig config;

  config.columnCount = 2;
  config.minColumnCells = 2;
  Fixture f(false, config);

  f.size = {15, 5};
  f.provider->first = "r0\nr1\nr2\nr3\nr4\nr5\nr6\nr7\nr8\nr9\n";
  f.provider->last = "a\nb\nc\n";
  f.settle();
  f.input(KeyEvent{.key = InputKey::END});
  f.settle();
  const auto accepted = f.frame();

  REQUIRE(accepted);
  REQUIRE(accepted->finalEnd);
  f.size.width = 17;
  f.pump();
  REQUIRE(f.executor.job);
  CHECK(f.frame() == accepted);
  take(scrollMixedDocument(*f.scene, f.node, 1));
  take(f.app->tree().read(f.node, [](const MixedDocumentView &view) {
    CHECK(detail::MixedViewAccess::state(view).rows == 1);
  }));
  f.settle(64);
  const auto status = take(mixedDocumentViewStatus(f.app->tree(), f.node));

  CHECK_FALSE(status.error);
  CHECK_FALSE(status.preparing);
  CHECK(status.effectiveColumnCount == 2);
  CHECK(f.frame()->intent.viewport == CellSize{7, 8});
}

TEST_CASE("visible table status uses only the accepted current-revision frame without source reads") {
  Fixture f;

  f.settle();

  const auto accepted = f.frame();

  REQUIRE(accepted);

  auto reservation = take(f.budget->reserve({16 * 1024, 0, 0, 0}));
  auto tableFrame = std::make_shared<detail::MixedProjectionFrame>();

  tableFrame->credit = std::move(reservation);
  tableFrame->intent = accepted->intent;
  tableFrame->rows = accepted->rows;

  bool inserted{};

  for (auto &row : tableFrame->rows) {
    if (auto *text = std::get_if<detail::MixedProjectionTextRow>(&row)) {
      text->table = MixedTableWindow{text->block, 3, 20, 2};
      inserted = true;
      break;
    }
  }

  REQUIRE(inserted);
  take(f.app->tree().edit(f.node, [&](MixedDocumentView &view) {
    detail::MixedViewAccess::state(view).frame = tableFrame;
  }));

  const auto reads = f.provider->reads.load();
  const auto status = take(mixedDocumentViewStatus(f.app->tree(), f.node));

  REQUIRE(status.table);
  CHECK(status.table->firstColumn == 3);
  CHECK(status.table->totalColumns == 20);
  CHECK(status.table->cellCount == 2);
  CHECK(f.provider->reads == reads);

  take(f.app->tree().edit(f.node, [](MixedDocumentView &view) {
    ++detail::MixedViewAccess::state(view).status.revision;
  }));
  CHECK_FALSE(take(mixedDocumentViewStatus(f.app->tree(), f.node)).table);
  CHECK(f.provider->reads == reads);
}

TEST_CASE("mixed focus marker toggles paint without source navigation reflow or keyboard focus changes") {
  for (const bool initial : {true, false}) {
    MixedDocumentViewConfig config;
    CHECK(config.showFocusMarker);
    config.showFocusMarker = initial;
    Fixture f(false, config);
    f.settle();
    const auto frame = f.frame();
    REQUIRE(frame);
    const auto reads = f.provider->reads.load();
    const auto focus = take(f.app->router().focused());
    std::uint64_t serial{}, navigation{};
    std::optional<MixedAnchor> anchor;
    take(f.app->tree().read(f.node, [&](const MixedDocumentView &view) {
      anchor = detail::MixedViewAccess::state(view).status.anchor;
      serial = detail::MixedViewAccess::state(view).serial;
      navigation = detail::MixedViewAccess::state(view).navigationSerial;
    }));
    const auto paint = [&] {
      Capture capture(*f.app->rasterGeometry());
      take(f.app->tree().frame([&] {
        take(f.app->tree().paint(f.node, capture));
      }));
      return capture;
    };
    const auto before = paint();
    CHECK((std::count(before.text.begin(), before.text.end(), ">") == 1) == initial);
    for (const bool show : {!initial, initial}) {
      take(setMixedDocumentFocusMarker(*f.scene, f.node, show));
      f.settle();
      const auto after = paint();
      CHECK((std::count(after.text.begin(), after.text.end(), ">") == 1) == show);
      CHECK(f.frame() == frame);
      CHECK(f.provider->reads == reads);
      CHECK(take(f.app->router().focused()) == focus);
      take(f.app->tree().read(f.node, [&](const MixedDocumentView &view) {
        const auto &state = detail::MixedViewAccess::state(view);
        CHECK(state.serial == serial);
        CHECK(state.navigationSerial == navigation);
        CHECK(state.source == f.source);
        CHECK(state.status.anchor == anchor);
      }));
      for (std::size_t i = 0; i < after.text.size(); ++i)
        if (after.text[i] != ">") {
          const auto prior = std::find(before.text.begin(), before.text.end(), after.text[i]);
          REQUIRE(prior != before.text.end());
          CHECK(after.textOrigins[i] == before.textOrigins[static_cast<std::size_t>(prior - before.text.begin())]);
        }
    }
    take(setMixedDocumentFocusMarker(*f.scene, f.node, false));
    f.input(KeyEvent{.key = InputKey::DOWN});
    f.settle();
    CHECK(take(f.app->router().focused()) == focus);
    CHECK(f.frame() != frame);
  }
}

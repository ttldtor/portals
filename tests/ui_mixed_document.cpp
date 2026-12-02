// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "../src/widgets/mixed_document_view_state.hpp"
#include <doctest.h>
#include <portals/layout_snapshot.hpp>
#include <portals/ui.hpp>
#include <portals/ui_mixed_document.hpp>

#include <array>
#include <atomic>
#include <source_location>
#include <thread>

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

  std::expected<BackgroundTicket, BackgroundError> submit(std::unique_ptr<BackgroundJob> &input) override {
    if (job) {
      return std::unexpected(BackgroundError::WOULD_BLOCK);
    }

    job = std::move(input);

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
  bool failed{};
  bool invalidRevision{};
  bool remapping{};
  std::uint64_t dataRevision{1};
  std::string_view first{"before\n"};
  std::string_view last{"after\nlast\n"};
  std::optional<ModelResource> linkResource;
  bool multipleLinks{};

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

      auto result =
        builder.text({block + 1, 1}, offset, text.substr(offset, count), offset + count == text.size(), spans);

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

    return MixedAnchorResolution{mapped, {anchor.resource.identity, {block.value - 1, 0}}};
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

  void pump() {
    take(app->scheduler().dispatch());
    take(scene->afterDispatch(*app));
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
  std::vector<CanvasPixelRect> destinations;
  std::vector<CanvasPixelRect> clips;
  std::vector<CellRect> cellClips;

  std::expected<void, TreeError> submit(std::span<const RenderCommand> commands) override {
    for (const auto &command : commands) {
      if (const auto *run = std::get_if<TextCommand>(&command)) {
        text.emplace_back(run->text.bytes());
        textStyles.push_back(run->style);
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

TEST_CASE("mixed scroll cap includes the active batch and permits reversal") {
  Fixture f(false, {.maxPendingRows = 6});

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

TEST_CASE("mixed absolute navigation supersedes old work before later relative input") {
  std::string text;

  for (unsigned row = 0; row != 100; ++row) {
    text += "line\n";
  }

  Fixture f;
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

TEST_CASE("a queued mixed completion is revalidated after hide or resize before commit") {
  Fixture f;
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

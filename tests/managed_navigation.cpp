// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>

#include "support/examples/replay/terminal.hpp"
#include <portals/managed.hpp>
#include <portals/managed_navigation.hpp>
#include <portals/ui.hpp>

#include <map>
#include <source_location>
#include <thread>

namespace {
using namespace portals;
constexpr ModelResource RESOURCE{{91, 1}, 1};
constexpr SourceStamp SESSION{92, 1};
constexpr CellSize VIEWPORT{40, 12};

template <class T, class E>
T take(std::expected<T, E> value, std::source_location where = std::source_location::current()) {
  INFO("API call at ", where.file_name(), ":", where.line());
  if (!value) {
    if constexpr (std::same_as<E, ManagedError>) {
      INFO("ManagedPhase=", static_cast<int>(value.error().phase), ", cause index=", value.error().cause.index());
      if (const auto *cause = std::get_if<TreeError>(&value.error().cause)) {
        INFO("TreeError=", static_cast<int>(*cause));
        REQUIRE(value.has_value());
      }
    } else if constexpr (std::is_enum_v<E>) {
      INFO("Typed error=", static_cast<int>(value.error()));
      REQUIRE(value.has_value());
    }
  }
  REQUIRE(value.has_value());

  if constexpr (!std::is_void_v<T>) {
    return std::move(*value);
  }
}

class Rows final : public ModelSnapshot<int> {
public:
  Rows(std::uint64_t revision, std::initializer_list<std::uint64_t> values) : ModelSnapshot(revision, values.size()) {
    for (const auto value : values) {
      index_.emplace(value, rows_.size());
      rows_.push_back({{value, 1}, static_cast<int>(value * revision)});
    }
  }

  ModelRows<int> read(RowRange range) const override {
    return {RangeState::READY, std::span(rows_).subspan(range.first, range.count), {}};
  }

  RowLookup locateRow(RowId id) const override {
    const auto found = index_.find(id.value);

    return found == index_.end() || id.generation != 1 ? RowLookup{RowLookupState::NOT_FOUND, 0}
                                                       : RowLookup{RowLookupState::FOUND, found->second};
  }

private:
  std::vector<ModelRow<int>> rows_;
  std::map<std::uint64_t, std::uint64_t> index_;
};

struct Fixture {
  example::ReplayTerminal terminal{{}, 5000, VIEWPORT};
  std::unique_ptr<Application> app = take(Application::create({}, terminal.clock()));
  std::unique_ptr<ManagedScene> scene;
  Node<Column> content;
  ManagedModel<int> model;

  explicit Fixture(ManagedOptions options = {})
      : scene(take(ManagedScene::create(*app, options))), content(take(scene->emplace<Column>(scene->root()))),
        model(take(scene->model<int>(std::make_shared<Rows>(1, std::initializer_list<std::uint64_t>{1, 2, 3, 4})))) {
  }

  void prepare() {
    take(scene->prepare(*app, VIEWPORT));
    std::optional<LayoutSnapshot> layout;

    take(app->tree().frame([&] {
      const auto bounds = take(CellRect::from({0, 0}, VIEWPORT));

      take(layoutTree(app->tree(), take(app->tree().root()), bounds, bounds));
      layout = take(LayoutSnapshot::capture(app->tree(), scene->root()));
    }));
    take(scene->prepareViews(*app, *layout));
  }

  Node<VirtualList<int>> list(ManagedModel<int> source) {
    return take(scene->virtualList<int>(content, source, [](const ModelRow<int> &row) {
      return take(GraphemeText::from(std::to_string(row.value)));
    }));
  }
};

std::optional<RowId> current(const ManagedNavigation &navigation) {
  const auto value = take(take(navigation.current()).snapshot());

  return value->value.row;
}

std::optional<RowId> selected(Fixture &fixture, Node<VirtualList<int>> node) {
  std::optional<RowId> value;

  take(fixture.app->tree().read(node, [&](const VirtualList<int> &view) {
    value = view.selection();
  }));

  return value;
}
} // namespace

TEST_CASE("navigation is owned by scene and remains usable without views") {
  Fixture fixture;
  auto shared = take(fixture.scene->navigation(fixture.model, RESOURCE, SESSION));
  auto separate = take(fixture.scene->navigation(fixture.model, RESOURCE, SESSION));

  CHECK_FALSE(current(shared));
  take(shared.navigate({3, 1}));
  CHECK(current(shared) == RowId{3, 1});
  CHECK_FALSE(current(separate));

  auto view = fixture.list(fixture.model);
  take(fixture.scene->bindNavigation(view, shared));
  fixture.prepare();
  CHECK(selected(fixture, view) == RowId{3, 1});
  take(fixture.scene->remove(view));
  take(shared.navigate({2, 1}));
  CHECK(current(shared) == RowId{2, 1});

  take(fixture.scene->close());
  CHECK(shared.navigate({1, 1}).error() == TreeError::CLOSED);
}

TEST_CASE("current selection and reading anchor are separate and same current is silent") {
  Fixture fixture;
  auto navigation = take(fixture.scene->navigation(fixture.model, RESOURCE, SESSION));
  auto source = take(navigation.current());
  std::size_t notifications{};

  take(fixture.scene->observe(source, [&](const NavigationPosition &) {
    ++notifications;
  }));
  fixture.prepare();
  take(navigation.navigate({3, 1}));
  fixture.prepare();
  const auto revision = take(source.snapshot())->revision;
  const auto count = notifications;

  take(navigation.navigate({3, 1}));
  fixture.prepare();
  CHECK(take(source.snapshot())->revision == revision);
  CHECK(notifications == count);
  take(navigation.setSelection(std::array<RowId, 1>{{{2, 1}}}));
  auto bookmark = take(ModelBookmark::create(RESOURCE, {PositionKind::ITEM, {4, 1}, 3, 1}));
  take(navigation.setReadingAnchor(bookmark));
  fixture.prepare();
  CHECK(current(navigation) == RowId{3, 1});
  CHECK(take(take(navigation.selection()).snapshot())->value.rows().front() == RowId{2, 1});
  CHECK(take(take(navigation.readingAnchor()).snapshot())->value.row == RowId{4, 1});
  CHECK(notifications == count);
}

TEST_CASE("three views share actual input and projection absence does not delete current") {
  Fixture fixture;
  auto navigation = take(fixture.scene->navigation(fixture.model, RESOURCE, SESSION));
  auto projection =
    take(fixture.scene->model<int>(std::make_shared<Rows>(1, std::initializer_list<std::uint64_t>{4, 2})));
  auto first = fixture.list(fixture.model);
  auto second = fixture.list(fixture.model);
  auto filtered = fixture.list(projection);

  take(fixture.scene->bindNavigation(first, navigation));
  take(fixture.scene->bindNavigation(second, navigation));
  CHECK_FALSE(fixture.scene->bindNavigation(filtered, navigation));
  take(fixture.scene->bindNavigation(filtered, navigation,
                                     NavigationBindingOptions{.projection = NavigationProjection::PRESERVES_ROW_IDS}));
  fixture.prepare();
  take(fixture.app->router().invoke(first, {Action::MOVE_END}));
  fixture.prepare();
  CHECK(current(navigation) == RowId{4, 1});
  CHECK(selected(fixture, second) == RowId{4, 1});
  CHECK(selected(fixture, filtered) == RowId{4, 1});

  take(navigation.navigate({3, 1}));
  fixture.prepare();
  CHECK_FALSE(selected(fixture, filtered));
  CHECK(current(navigation) == RowId{3, 1});
  take(scrollVirtualList(fixture.app->tree(), first, 1));
  fixture.prepare();
  CHECK(current(navigation) == RowId{3, 1});
}

TEST_CASE("deletion uses declared proof and otherwise preserves unresolved bookmark") {
  Fixture fixture;
  auto navigation = take(fixture.scene->navigation(fixture.model, RESOURCE, SESSION));

  take(navigation.navigate({3, 1}));
  const auto changes = take(PositionChangeMap::create(1, 2, 4, std::array{PositionChange::splice(2, 1, 0)}));
  take(navigation.setChangeMap(changes));
  take(
    take(fixture.model.publisher()).publish(std::make_shared<Rows>(2, std::initializer_list<std::uint64_t>{1, 2, 4})));
  take(fixture.app->scheduler().dispatch());
  fixture.prepare();
  CHECK(current(navigation) == RowId{4, 1});
  CHECK(take(take(navigation.current()).snapshot())->value.resolution == PositionResolution::NEAREST);

  take(take(fixture.model.publisher()).publish(std::make_shared<Rows>(3, std::initializer_list<std::uint64_t>{1, 2})));
  take(fixture.app->scheduler().dispatch());
  fixture.prepare();
  CHECK(current(navigation) == RowId{4, 1});
  CHECK(take(take(navigation.current()).snapshot())->value.resolution == PositionResolution::INCOMPATIBLE);
}

TEST_CASE("generic resolution rejects stale reply after newer navigation") {
  Fixture fixture;
  auto navigation = take(fixture.scene->navigation(RESOURCE, SESSION));
  auto bookmark = take(ModelBookmark::create(RESOURCE, {PositionKind::ITEM, {2, 1}, 1, 1}));

  take(navigation.setCurrent(bookmark));
  auto request = take(navigation.beginResolve(2));
  take(navigation.clearCurrent());
  PositionReply reply{
    RESOURCE, SESSION, 2, request.sequence, PositionResolution::EXACT, {PositionKind::ITEM, {2, 1}, 1, 2}};
  CHECK_FALSE(take(navigation.applyReply(reply)));
  CHECK_FALSE(current(navigation));
}

TEST_CASE("wrong thread foreign scene and callback removal are checked") {
  Fixture fixture;
  Fixture foreign;
  auto navigation = take(fixture.scene->navigation(fixture.model, RESOURCE, SESSION));
  auto view = fixture.list(fixture.model);
  auto other = foreign.list(foreign.model);

  CHECK_FALSE(foreign.scene->bindNavigation(other, navigation));
  std::optional<TreeError> failure;
  std::thread worker([&] {
    auto result = navigation.navigate({1, 1});
    failure = result.error();
  });
  worker.join();
  CHECK(failure == TreeError::WRONG_THREAD);
  take(fixture.scene->bindNavigation(view, navigation));
  take(fixture.scene->observe(take(navigation.current()), [&](const NavigationPosition &value) {
    if (value.row) {
      take(fixture.scene->remove(view));
    }
  }));
  take(navigation.navigate({2, 1}));
  fixture.prepare();
  CHECK(current(navigation) == RowId{2, 1});
}

TEST_CASE("same record revision refreshes bookmark without navigation delivery") {
  Fixture fixture;
  auto navigation = take(fixture.scene->navigation(fixture.model));
  auto independent = take(fixture.scene->navigation(fixture.model));
  auto channel = take(navigation.current());

  take(navigation.navigate({3, 1}));
  take(independent.navigate({1, 1}));
  CHECK(take(navigation.bookmark())->resource() == take(independent.bookmark())->resource());
  fixture.prepare();
  const auto published = take(channel.snapshot())->revision;

  take(take(fixture.model.publisher())
         .publish(std::make_shared<Rows>(2, std::initializer_list<std::uint64_t>{4, 3, 2, 1})));
  take(fixture.app->scheduler().dispatch());
  fixture.prepare();
  CHECK(take(channel.snapshot())->revision == published);
  CHECK(take(navigation.bookmark())->position().revision == 2);
  CHECK(take(navigation.bookmark())->position().offset == 1);
  const auto proof = take(PositionChangeMap::create(2, 3, 4, std::array{PositionChange::splice(1, 1, 0)}));

  take(navigation.setChangeMap(proof));
  take(
    take(fixture.model.publisher()).publish(std::make_shared<Rows>(3, std::initializer_list<std::uint64_t>{4, 2, 1})));
  take(fixture.app->scheduler().dispatch());
  fixture.prepare();
  CHECK(current(navigation) == RowId{2, 1});
  CHECK(current(independent) == RowId{1, 1});
}

TEST_CASE("reading synchronization maps stable anchors across different projection orders") {
  Fixture fixture;
  auto navigation = take(fixture.scene->navigation(fixture.model));
  auto projection =
    take(fixture.scene->model<int>(std::make_shared<Rows>(1, std::initializer_list<std::uint64_t>{4, 3, 2, 1})));
  auto first = fixture.list(fixture.model);
  auto second = fixture.list(projection);
  auto third = fixture.list(fixture.model);
  const SizePolicy oneRow{.width = {.preferred = 0, .mode = SizeMode::FLEX},
                          .height = {.minimum = 1, .preferred = 1, .maximum = 1, .mode = SizeMode::FIXED}};

  take(setSizePolicy(fixture.app->tree(), first, oneRow));
  take(setSizePolicy(fixture.app->tree(), second, oneRow));
  take(setSizePolicy(fixture.app->tree(), third, oneRow));
  take(fixture.scene->bindNavigation(first, navigation, {.readingAnchor = true}));
  take(fixture.scene->bindNavigation(second, navigation,
                                     {.projection = NavigationProjection::PRESERVES_ROW_IDS, .readingAnchor = true}));
  take(fixture.scene->bindNavigation(third, navigation, {.readingAnchor = true}));
  take(navigation.navigate({1, 1}));
  fixture.prepare();
  take(scrollVirtualList(fixture.app->tree(), first, 1));
  fixture.prepare();
  CHECK(current(navigation) == RowId{1, 1});
  CHECK(take(take(navigation.readingAnchor()).snapshot())->value.row == RowId{2, 1});
  std::optional<RowId> secondAnchor;
  std::uint64_t secondOffset{};
  std::optional<RowId> thirdAnchor;

  take(fixture.app->tree().read(second, [&](const VirtualList<int> &view) {
    secondAnchor = view.anchorRow();
    secondOffset = view.scrollState().rasterOffset();
  }));
  take(fixture.app->tree().read(third, [&](const VirtualList<int> &view) {
    thirdAnchor = view.anchorRow();
  }));
  CHECK(secondAnchor == RowId{2, 1});
  CHECK(secondOffset == 2);
  CHECK(thirdAnchor == RowId{2, 1});
}

TEST_CASE("table input publishes stable current and remains independent from focus") {
  Fixture fixture;
  auto navigation = take(fixture.scene->navigation(fixture.model));
  auto list = fixture.list(fixture.model);
  const TableColumn<int> columns[]{{{1, 1}, take(GraphemeText::from("Value")), 8, [](const int &value) {
                                      return take(GraphemeText::from(std::to_string(value)));
                                    }}};
  auto table = take(fixture.scene->virtualTable<int>(fixture.content, fixture.model, columns));

  take(fixture.scene->bindNavigation(table, navigation));
  take(fixture.scene->bindNavigation(list, navigation));
  fixture.prepare();
  take(fixture.app->router().invoke(table, {Action::MOVE_END}));
  fixture.prepare();
  fixture.prepare();
  CHECK(current(navigation) == RowId{4, 1});
  CHECK(selected(fixture, list) == RowId{4, 1});
}

TEST_CASE("resolution cancellation closes pending work and is safe under callback reentry") {
  Fixture fixture;
  auto navigation = take(fixture.scene->navigation(RESOURCE, SESSION));
  auto first = take(ModelBookmark::create(RESOURCE, {PositionKind::ITEM, {1, 1}, 0, 1}));
  auto second = take(ModelBookmark::create(RESOURCE, {PositionKind::ITEM, {2, 1}, 1, 1}));

  take(navigation.setCurrent(first));
  const auto old = take(navigation.beginResolve(2));
  auto token = take(navigation.stopToken());
  std::stop_callback reenter(token, [&] {
    take(navigation.setCurrent(second));
  });

  take(navigation.clearCurrent());
  CHECK(token.stop_requested());
  CHECK(current(navigation) == RowId{2, 1});
  CHECK_FALSE(take(navigation.applyReply(
    {RESOURCE, SESSION, 2, old.sequence, PositionResolution::EXACT, {PositionKind::ITEM, {1, 1}, 0, 2}})));
  take(navigation.beginResolve(3));
  auto pending = take(navigation.stopToken());

  take(fixture.scene->close());
  CHECK(pending.stop_requested());
  CHECK(navigation.current().error() == TreeError::CLOSED);
}

TEST_CASE("pending view input cannot roll back a newer shared current") {
  class PendingRows final : public ModelSnapshot<int> {
  public:
    PendingRows() : ModelSnapshot(1, 4) {
    }

    ModelRows<int> read(RowRange) const override {
      return {RangeState::PENDING, {}, {}};
    }

    RowLookup locateRow(RowId id) const override {
      return id.value >= 1 && id.value <= 4 && id.generation == 1 ? RowLookup{RowLookupState::FOUND, id.value - 1}
                                                                  : RowLookup{RowLookupState::NOT_FOUND, 0};
    }
  };

  Fixture fixture;
  auto model = take(fixture.scene->model<int>(std::make_shared<PendingRows>()));
  auto navigation = take(fixture.scene->navigation(model));
  std::optional<ModelRequest<int>> work;
  auto list = take(fixture.scene->virtualList<int>(
    fixture.content, model,
    [](const ModelRow<int> &row) {
      return take(GraphemeText::from(std::to_string(row.value)));
    },
    {}, {},
    [&](const ModelFrame<int> &, const std::optional<ModelRequest<int>> &request) -> std::expected<void, TreeError> {
      if (request) {
        work = *request;
      }

      return {};
    }));

  take(fixture.scene->bindNavigation(list, navigation));
  fixture.prepare();
  REQUIRE(work.has_value());
  take(fixture.app->router().invoke(list, {Action::MOVE_END}));
  fixture.prepare();
  CHECK_FALSE(current(navigation));
  take(navigation.navigate({2, 1}));
  fixture.prepare();
  REQUIRE(work.has_value());
  take(work->complete(std::make_shared<Rows>(1, std::initializer_list<std::uint64_t>{1, 2, 3, 4})));
  take(fixture.app->scheduler().dispatch());
  fixture.prepare();
  CHECK(current(navigation) == RowId{2, 1});
  CHECK(selected(fixture, list) == RowId{2, 1});
}

TEST_CASE("hiding a view cancels positional input without publishing its old selection") {
  Fixture fixture;
  auto navigation = take(fixture.scene->navigation(fixture.model));
  auto list = fixture.list(fixture.model);

  take(fixture.scene->bindNavigation(list, navigation));
  fixture.prepare();
  take(setVirtualListSelection(fixture.app->tree(), list, RowId{1, 1}));
  take(fixture.app->router().invoke(list, {Action::MOVE_END}));
  take(fixture.app->tree().setVisible(list, false));
  fixture.prepare();
  CHECK_FALSE(current(navigation));
  take(fixture.app->tree().setVisible(list, true));
  fixture.prepare();
  CHECK_FALSE(current(navigation));
}

TEST_CASE("rejected navigation factory preserves remaining scene state capacity") {
  Fixture fixture(ManagedOptions{.maxStates = 2});
  auto first = take(fixture.scene->state(7));
  auto rejected = fixture.scene->navigation(fixture.model);

  REQUIRE_FALSE(rejected);
  CHECK(std::get<TreeError>(rejected.error().cause) == TreeError::NODE_LIMIT);
  auto second = take(fixture.scene->state(8));

  CHECK(take(first.snapshot())->value == 7);
  CHECK(take(second.snapshot())->value == 8);
  CHECK_FALSE(fixture.scene->state(9));
}

TEST_CASE("observer close is checked during delivery and succeeds after callback") {
  Fixture fixture;
  auto navigation = take(fixture.scene->navigation(fixture.model));
  auto saved = take(navigation.current());
  std::optional<TreeError> closeError;

  take(fixture.scene->observe(saved, [&](const NavigationPosition &value) {
    if (value.row) {
      const auto attempted = fixture.scene->close();

      if (!attempted) {
        closeError = std::get<TreeError>(attempted.error().cause);
      }
    }
  }));
  fixture.prepare();
  take(navigation.navigate({2, 1}));
  take(fixture.scene->prepare(*fixture.app, VIEWPORT));
  CHECK(closeError == TreeError::WOULD_BLOCK);
  CHECK(current(navigation) == RowId{2, 1});
  take(fixture.scene->close());
  CHECK(navigation.current().error() == TreeError::CLOSED);
  CHECK(take(saved.snapshot())->value.row == RowId{2, 1});
}

TEST_CASE("failed reconciliation retries the same model revision without current notification") {
  class RetryRows final : public ModelSnapshot<int> {
  public:
    RetryRows()
        : ModelSnapshot(2, 4), rows_(std::make_shared<Rows>(2, std::initializer_list<std::uint64_t>{4, 3, 2, 1})) {
    }

    ModelRows<int> read(RowRange range) const override {
      return rows_->read(range);
    }

    RowLookup locateRow(RowId id) const override {
      if (++attempts_ == 1) {
        throw std::bad_alloc();
      }

      return rows_->locateRow(id);
    }

    std::size_t attempts() const noexcept {
      return attempts_;
    }

  private:
    std::shared_ptr<const ModelSnapshot<int>> rows_;
    mutable std::size_t attempts_{};
  };

  Fixture fixture;
  auto navigation = take(fixture.scene->navigation(fixture.model));
  auto channel = take(navigation.current());

  take(navigation.navigate({3, 1}));
  fixture.prepare();
  const auto published = take(channel.snapshot())->revision;
  auto rows = std::make_shared<RetryRows>();

  take(take(fixture.model.publisher()).publish(rows));
  take(fixture.app->scheduler().dispatch());
  const auto failed = fixture.scene->prepare(*fixture.app, VIEWPORT);

  REQUIRE_FALSE(failed);
  CHECK(failed.error() == TreeError::NO_MEMORY);
  CHECK(take(navigation.bookmark())->position().revision == 1);
  take(fixture.scene->prepare(*fixture.app, VIEWPORT));
  CHECK(rows->attempts() == 2);
  CHECK(take(navigation.bookmark())->position().revision == 2);
  CHECK(take(navigation.bookmark())->position().offset == 1);
  CHECK(take(channel.snapshot())->revision == published);
}

TEST_CASE("reading reconciliation retry preserves an already committed nearest current") {
  class RetryReadingRows final : public ModelSnapshot<int> {
  public:
    RetryReadingRows()
        : ModelSnapshot(2, 3), rows_(std::make_shared<Rows>(2, std::initializer_list<std::uint64_t>{1, 2, 4})) {
    }

    ModelRows<int> read(RowRange range) const override {
      return rows_->read(range);
    }

    RowLookup locateRow(RowId id) const override {
      if (id == RowId{4, 1} && ++readingAttempts_ == 1) {
        throw std::bad_alloc();
      }

      return rows_->locateRow(id);
    }

    std::size_t readingAttempts() const noexcept {
      return readingAttempts_;
    }

  private:
    std::shared_ptr<const ModelSnapshot<int>> rows_;
    mutable std::size_t readingAttempts_{};
  };

  Fixture fixture;
  auto navigation = take(fixture.scene->navigation(fixture.model));
  auto channel = take(navigation.current());
  std::size_t nearestNotifications{};

  take(fixture.scene->observe(channel, [&](const NavigationPosition &value) {
    if (value.resolution == PositionResolution::NEAREST) {
      ++nearestNotifications;
    }
  }));
  take(navigation.navigate({3, 1}));
  const auto resource = take(navigation.bookmark())->resource();
  auto reading = take(ModelBookmark::create(resource, {PositionKind::ITEM, {4, 1}, 3, 1}));

  take(navigation.setReadingAnchor(reading));
  fixture.prepare();
  const auto changes = take(PositionChangeMap::create(1, 2, 4, std::array{PositionChange::splice(2, 1, 0)}));
  auto rows = std::make_shared<RetryReadingRows>();

  take(navigation.setChangeMap(changes));
  take(take(fixture.model.publisher()).publish(rows));
  take(fixture.app->scheduler().dispatch());
  const auto failed = fixture.scene->prepare(*fixture.app, VIEWPORT);

  REQUIRE_FALSE(failed);
  CHECK(failed.error() == TreeError::NO_MEMORY);
  CHECK(current(navigation) == RowId{4, 1});
  const auto committed = take(channel.snapshot());

  CHECK(committed->value.resolution == PositionResolution::NEAREST);
  CHECK(take(navigation.bookmark())->position().revision == 2);
  CHECK(take(navigation.readingBookmark())->position().revision == 1);
  take(fixture.scene->prepare(*fixture.app, VIEWPORT));
  CHECK(rows->readingAttempts() == 2);
  CHECK(take(navigation.readingBookmark())->position().revision == 2);
  CHECK(take(channel.snapshot())->revision == committed->revision);
  CHECK(take(channel.snapshot())->value.resolution == PositionResolution::NEAREST);
  CHECK(nearestNotifications == 1);
  fixture.prepare();
  CHECK(take(channel.snapshot())->revision == committed->revision);
  CHECK(nearestNotifications == 1);
}

TEST_CASE("exact metadata reconciliation does not require a ready row payload") {
  class PendingMetadataRows final : public ModelSnapshot<int> {
  public:
    PendingMetadataRows() : ModelSnapshot(2, 4) {
    }

    ModelRows<int> read(RowRange) const override {
      ++payloadReads_;

      return {RangeState::PENDING, {}, {}};
    }

    RowLookup locateRow(RowId id) const override {
      return id.value >= 1 && id.value <= 4 && id.generation == 1 ? RowLookup{RowLookupState::FOUND, 4 - id.value}
                                                                  : RowLookup{RowLookupState::NOT_FOUND, 0};
    }

    std::size_t payloadReads() const noexcept {
      return payloadReads_;
    }

  private:
    mutable std::size_t payloadReads_{};
  };

  Fixture fixture;
  auto navigation = take(fixture.scene->navigation(fixture.model));
  auto channel = take(navigation.current());

  take(navigation.navigate({3, 1}));
  fixture.prepare();
  const auto published = take(channel.snapshot())->revision;
  auto rows = std::make_shared<PendingMetadataRows>();

  take(take(fixture.model.publisher()).publish(rows));
  take(fixture.app->scheduler().dispatch());
  take(fixture.scene->prepare(*fixture.app, VIEWPORT));
  CHECK(take(navigation.bookmark())->position().revision == 2);
  CHECK(take(navigation.bookmark())->position().offset == 1);
  CHECK(take(channel.snapshot())->revision == published);
  CHECK(take(channel.snapshot())->value.resolution == PositionResolution::EXACT);
  CHECK(rows->payloadReads() == 0);
}

namespace {
class AppLoopRows final : public ModelSnapshot<int> {
public:
  AppLoopRows() : ModelSnapshot(1, ROW_COUNT) {
    for (std::size_t index = 0; index < rows_.size(); ++index) {
      rows_[index] = {{index + 1, 1}, static_cast<int>(index + 1)};
    }
  }

  ModelRows<int> read(RowRange range) const override {
    ++reads;
    return {RangeState::READY, std::span(rows_).subspan(static_cast<std::size_t>(range.first), range.count), {}};
  }

  RowLookup locateRow(RowId id) const override {
    return id.generation == 1 && id.value && id.value <= rows_.size() ? RowLookup{RowLookupState::FOUND, id.value - 1}
                                                                      : RowLookup{RowLookupState::NOT_FOUND, 0};
  }

  mutable std::size_t reads{};

private:
  static constexpr std::size_t ROW_COUNT = 12;
  std::array<ModelRow<int>, ROW_COUNT> rows_;
};

// The clock advances only at explicit app.step boundaries. No helper dispatches,
// arranges, prepares, invokes the router, or injects an extra input to settle a frame.
struct AppLoopTerminal final : ApplicationReadyTerminal {
  std::uint64_t time{};
  std::optional<InputEvent> input;
  std::size_t inputs{};
  std::size_t submissions{};
  std::string pending;
  bool closed{};

  SchedulerClock clock() noexcept {
    return {[](void *context) noexcept {
              return static_cast<AppLoopTerminal *>(context)->time;
            },
            this};
  }

  TerminalRead poll(std::stop_token) override {
    TerminalRead result;
    if (input) {
      result.events.emplace_back(std::move(*input));
      input.reset();
      ++inputs;
    } else {
      result.status = TerminalStatus::DEADLINE;
    }
    return result;
  }

  std::expected<CellSize, TerminalError> size() const override {
    return CellSize{40, 12};
  }

  std::expected<void, TerminalError> submit(std::string bytes) override {
    if (!pending.empty()) {
      return std::unexpected(TerminalError{TerminalErrorKind::OUTPUT_PENDING});
    }
    pending = std::move(bytes);
    ++submissions;
    return {};
  }

  TerminalWrite flushReady(std::stop_token) override {
    const auto count = pending.size();
    pending.clear();
    return {TerminalStatus::PROGRESS, count, 0, {}};
  }

  std::expected<void, TerminalError> close() noexcept override {
    closed = true;
    return {};
  }
};

// Cleanup runs before the borrowed scene and terminal leave scope, including
// doctest REQUIRE exits. The Application session must never outlive its scene.
struct AppLoopCleanup {
  Application &app;
  bool started{};

  ~AppLoopCleanup() {
    if (started) {
      app.requestStop();
      (void)app.step();
    }
  }
};

GraphemeText appLoopFormat(int value) {
  return take(GraphemeText::from(std::to_string(value)));
}

struct AppLoopFixture {
  AppLoopTerminal terminal;
  std::unique_ptr<Application> app;
  std::unique_ptr<ManagedScene> scene;
  AppLoopCleanup cleanup;
  std::shared_ptr<AppLoopRows> rows = std::make_shared<AppLoopRows>();
  ManagedModel<int> model;
  ManagedNavigation shared;
  ui::Ref<VirtualList<int>> list;
  ui::Ref<VirtualTable<int>> table;

  explicit AppLoopFixture(std::size_t passes = 3, bool focusTable = true)
      : app(take(Application::create({.maxPreparationPasses = passes}, terminal.clock()))),
        scene(take(ManagedScene::create(*app))), cleanup{*app} {
    model = take(scene->model<int>(rows));
    const std::array columns{
      TableColumn<int>{.id = {1, 1}, .header = appLoopFormat(0), .width = 8, .format = appLoopFormat}};
    // Keep the tiny source covered: a native move must not accidentally trigger
    // an unrelated range LAYOUT and repair the missing late-navigation refresh.
    VirtualListOptions listOptions;
    listOptions.overscan_rows = rows->rowCount();
    VirtualTableOptions tableOptions;
    tableOptions.overscan_rows = rows->rowCount();
    take(ui::mount(*scene, ui::row(ui::virtualList<int>(
                                     list, model,
                                     [](const ModelRow<int> &row) {
                                       return appLoopFormat(row.value);
                                     },
                                     listOptions),
                                   ui::virtualTable<int>(table, model, columns, tableOptions))
                             .height(6)));
    shared = take(scene->navigation(model));
    take(scene->bindNavigation(list.node(), shared, {.readingAnchor = true}));
    take(scene->bindNavigation(table.node(), shared, {.readingAnchor = true}));
    take(shared.navigate({1, 1}));
    if (focusTable) {
      take(scene->focus(table.node()));
    } else {
      take(scene->focus(list.node()));
    }
    if (passes == 1) {
      // Consumer admission may legitimately require initial LAYOUT convergence.
      // Settle that fixture setup before starting the one-pass runner; the
      // measured input and every subsequent idle frame use only app.step().
      const auto bounds = take(CellRect::from({}, {40, 12}));
      for (int setup = 0; setup < 3; ++setup) {
        take(scene->prepare(*app, {40, 12}));
        std::optional<LayoutSnapshot> layout;
        take(app->tree().frame([&] {
          take(layoutTree(app->tree(), app->root(), bounds, bounds));
          layout = take(LayoutSnapshot::capture(app->tree(), app->root()));
        }));
        take(scene->prepareViews(*app, *layout));
      }
    }
    take(app->start(*scene, terminal));
    cleanup.started = true;
    step();
    REQUIRE(terminal.submissions > 0);
    REQUIRE(selection(list.node()) == RowId{1, 1});
    REQUIRE(selection(table.node()) == RowId{1, 1});
    idle(3);
  }

  ApplicationStep step() {
    terminal.time += 100;
    auto result = take(app->step());
    REQUIRE_FALSE(result.finished);
    return result;
  }

  void idle(int count) {
    for (int index = 0; index < count; ++index) {
      step();
    }
  }

  template <class W> std::optional<RowId> selection(Node<W> node) {
    std::optional<RowId> selected;
    take(app->tree().read(node, [&](const auto &view) {
      selected = view.selection();
    }));
    return selected;
  }

  template <class W> std::optional<RowId> anchor(Node<W> node) {
    std::optional<RowId> value;
    take(app->tree().read(node, [&](const auto &view) {
      value = view.anchorRow();
    }));
    return value;
  }

  void checkQuiet() {
    CHECK(terminal.inputs == 1);
    CHECK(app->scheduler().metrics().control.pending == 0);
    CHECK(app->scheduler().metrics().data.pending == 0);
    const auto frames = app->stats().frames;
    const auto submissions = terminal.submissions;
    const auto reads = rows->reads;
    idle(10);
    CHECK(app->stats().frames == frames);
    CHECK(terminal.submissions == submissions);
    CHECK(rows->reads == reads);
  }
};

void checkCurrentAppLoop(std::size_t passes, bool focusTable) {
  AppLoopFixture fixture(passes, focusTable);
  fixture.terminal.input = KeyEvent{InputKey::DOWN};
  const auto inputStep = fixture.step();
  REQUIRE(fixture.terminal.inputs == 1);
  REQUIRE(inputStep.stats.inputs == 1);
  REQUIRE(current(fixture.shared) == RowId{2, 1});
  fixture.step();
  CHECK(fixture.selection(fixture.list.node()) == RowId{2, 1});
  CHECK(fixture.selection(fixture.table.node()) == RowId{2, 1});
  fixture.idle(19);
  CHECK(fixture.selection(fixture.list.node()) == RowId{2, 1});
  CHECK(fixture.selection(fixture.table.node()) == RowId{2, 1});
  CHECK(current(fixture.shared) == RowId{2, 1});
  fixture.checkQuiet();
}

TEST_CASE("one native DOWN reaches the earlier shared view during application idle") {
  checkCurrentAppLoop(3, true);
}

TEST_CASE("shared current settles with reverse native focus order") {
  checkCurrentAppLoop(3, false);
}

TEST_CASE("late shared current survives a one-pass preparation budget") {
  checkCurrentAppLoop(1, true);
}

TEST_CASE("one native scroll shares reading during idle without moving current") {
  AppLoopFixture fixture;
  const auto geometry = take(fixture.app->tree().inspect(fixture.table.node())).geometry.surface;
  fixture.terminal.input =
    MouseInputEvent{geometry.origin().x + 1, geometry.origin().y + 1, MouseButton::WHEEL_DOWN, MouseAction::SCROLL};
  fixture.step();
  REQUIRE(fixture.terminal.inputs == 1);
  REQUIRE(take(take(fixture.shared.readingAnchor()).snapshot())->value.row == RowId{2, 1});
  REQUIRE(current(fixture.shared) == RowId{1, 1});
  fixture.step();
  CHECK(fixture.anchor(fixture.list.node()) == RowId{2, 1});
  CHECK(fixture.anchor(fixture.table.node()) == RowId{2, 1});
  fixture.idle(19);
  CHECK(fixture.anchor(fixture.list.node()) == RowId{2, 1});
  CHECK(fixture.anchor(fixture.table.node()) == RowId{2, 1});
  CHECK(current(fixture.shared) == RowId{1, 1});
  fixture.checkQuiet();
}

TEST_CASE("a native cancellation reentry refreshes latest current after removing its source view") {
  AppLoopFixture fixture;
  take(fixture.shared.beginResolve(1));
  bool cancelled{};
  std::stop_callback reenter(take(fixture.shared.stopToken()), [&] {
    take(fixture.shared.navigate({3, 1}));
    take(fixture.app->tree().remove(fixture.table.node()));
    cancelled = true;
  });
  fixture.terminal.input = KeyEvent{InputKey::DOWN};
  fixture.step();
  REQUIRE(cancelled);
  REQUIRE(current(fixture.shared) == RowId{3, 1});
  fixture.step();
  CHECK(fixture.selection(fixture.list.node()) == RowId{3, 1});
  fixture.idle(19);
  CHECK(fixture.selection(fixture.list.node()) == RowId{3, 1});
  CHECK(current(fixture.shared) == RowId{3, 1});
  fixture.checkQuiet();
}
} // namespace

TEST_CASE("generic source checkpoints restore channels and reset has explicit precedence") {
  Fixture fixture;
  auto navigation = take(fixture.scene->navigation(RESOURCE, SESSION));
  const ModelResource other{{101, 2}, 3};
  const SourceStamp incarnation{102, 4};
  auto bookmark = take(ModelBookmark::create(RESOURCE, {PositionKind::ITEM, {2, 1}, 0, 1}));
  take(navigation.setCurrent(bookmark));
  take(navigation.setSelection(std::array{RowId{2, 1}, RowId{3, 1}}));
  take(navigation.setReadingAnchor(bookmark));
  auto initial = take(ModelBookmark::create(other, {PositionKind::ITEM, {7, 2}, 0, 1}));
  take(navigation.setSource(other, incarnation, initial));
  CHECK(current(navigation) == RowId{7, 2});
  CHECK(take(take(navigation.selection()).snapshot())->value.rows().empty());
  CHECK_FALSE(take(navigation.readingBookmark()));
  take(navigation.setSource(RESOURCE, SESSION));
  CHECK(current(navigation) == RowId{2, 1});
  CHECK(take(take(navigation.selection()).snapshot())->value.rows().size() == 2);
  REQUIRE(take(navigation.readingBookmark()));
  CHECK(take(navigation.readingBookmark())->resource() == bookmark.resource());
  CHECK(take(navigation.readingBookmark())->position().row == bookmark.position().row);
  take(navigation.setSource(RESOURCE, SESSION, {}, {.restore = ModelRestorePolicy::RESET}));
  CHECK_FALSE(current(navigation));
  CHECK(take(take(navigation.selection()).snapshot())->value.rows().empty());
  CHECK_FALSE(take(navigation.readingBookmark()));
}

TEST_CASE("generic source checkpoint capacity failure preserves request and all installed channels") {
  Fixture fixture;
  auto navigation = take(fixture.scene->navigation(RESOURCE, SESSION, {.maxCheckpointBytes = 1}));
  auto bookmark = take(ModelBookmark::create(RESOURCE, {PositionKind::ITEM, {2, 1}, 0, 1}));
  take(navigation.setCurrent(bookmark));
  auto request = take(navigation.beginResolve(2));
  auto stop = take(navigation.stopToken());
  CHECK_FALSE(navigation.setSource({{101, 2}, 3}, {102, 4}));
  CHECK(current(navigation) == RowId{2, 1});
  CHECK_FALSE(stop.stop_requested());
  CHECK(take(navigation.applyReply(
    {RESOURCE, SESSION, 2, request.sequence, PositionResolution::EXACT, {PositionKind::ITEM, {3, 1}, 0, 2}})));
}

TEST_CASE("generic source cancellation callback observes installed destination and may navigate again") {
  Fixture fixture;
  auto navigation = take(fixture.scene->navigation(RESOURCE, SESSION));
  take(navigation.setCurrent(take(ModelBookmark::create(RESOURCE, {PositionKind::ITEM, {2, 1}, 0, 1}))));
  take(navigation.beginResolve(2));
  const ModelResource other{{101, 2}, 3};
  const SourceStamp incarnation{102, 4};
  bool observed{};
  std::stop_callback callback(take(navigation.stopToken()), [&] {
    observed = true;
    CHECK(take(navigation.bookmark())->resource() == other);
    CHECK(take(take(navigation.current()).snapshot())->value.resource == other);
    take(navigation.setCurrent(take(ModelBookmark::create(other, {PositionKind::ITEM, {9, 2}, 0, 2}))));
  });
  take(
    navigation.setSource(other, incarnation, take(ModelBookmark::create(other, {PositionKind::ITEM, {7, 2}, 0, 1}))));
  CHECK(observed);
  CHECK(current(navigation) == RowId{9, 2});
}

TEST_CASE("generic incarnation renewal advances only current snapshot and same source stays silent") {
  Fixture fixture;
  auto navigation = take(fixture.scene->navigation(RESOURCE, SESSION));
  take(navigation.setCurrent(take(ModelBookmark::create(RESOURCE, {PositionKind::ITEM, {2, 1}, 0, 1}))));
  const auto currentBefore = take(take(navigation.current()).snapshot());
  const auto selectionBefore = take(take(navigation.selection()).snapshot());
  const auto readingBefore = take(take(navigation.readingAnchor()).snapshot());
  const SourceStamp reopened{SESSION.instance, SESSION.epoch + 1};
  std::size_t deliveries{};
  take(fixture.scene->observe(take(navigation.current()), [&](const NavigationPosition &) {
    ++deliveries;
  }));
  fixture.prepare();
  deliveries = 0;
  take(navigation.setSource(RESOURCE, reopened));
  const auto currentAfter = take(take(navigation.current()).snapshot());
  CHECK(currentAfter->value == currentBefore->value);
  CHECK(currentAfter->revision == currentBefore->revision + 1);
  CHECK(take(take(navigation.selection()).snapshot()) == selectionBefore);
  CHECK(take(take(navigation.readingAnchor()).snapshot()) == readingBefore);
  fixture.prepare();
  CHECK(deliveries == 1);
  take(navigation.setSource(RESOURCE, reopened));
  CHECK(take(take(navigation.current()).snapshot()) == currentAfter);
  fixture.prepare();
  CHECK(deliveries == 1);
  take(navigation.setCurrent(*take(navigation.bookmark())));
  CHECK(take(take(navigation.current()).snapshot()) == currentAfter);
}

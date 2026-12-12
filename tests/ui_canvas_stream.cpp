// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/ui.hpp>

#include <cstdlib>
#include <iostream>
#include <source_location>

namespace {
using namespace portals;

void check(bool condition, const char *message) {
  if (!condition) {
    std::cerr << message << '\n';
    std::abort();
  }
}

template <class T, class E>
T take(std::expected<T, E> result, std::source_location origin = std::source_location::current()) {
  if (!result) {
    std::cerr << origin.function_name() << ':' << origin.line() << " unexpected error\n";
    std::abort();
  }

  if constexpr (!std::is_void_v<T>) {
    return std::move(*result);
  }
}

class UnusedRenderer final : public RasterRenderer {
public:
  std::size_t calls{};

  RasterWriterProfile profile() const noexcept override {
    return {1, 1, true, true, true};
  }

  std::expected<RasterPayload, SceneWriterError> prepare(const RasterCommand &, RasterPreparation &,
                                                         std::stop_token) override {
    ++calls;

    return std::unexpected(SceneWriterError{SceneWriterErrorKind::PREPARATION_FAILED});
  }
};

struct Fixture {
  RasterContext resources = take(RasterContext::create());
  std::shared_ptr<UnusedRenderer> renderer = std::make_shared<UnusedRenderer>();
  std::unique_ptr<Application> app;
  std::unique_ptr<ManagedScene> scene;

  Fixture() {
    ApplicationOptions options;

    options.raster.emplace();
    options.raster->renderer = renderer;
    options.raster->writer.geometry = {{1, 1}, 1, RasterGeometryProvenance::EXPLICIT_OVERRIDE, resources.domainId()};
    options.raster->writer.profile = renderer->profile();
    options.raster->writer.limits.max_output_bytes = options.terminal.max_output_bytes;
    options.raster->writer.output_capacity_bytes = options.terminal.max_output_bytes;
    app = take(Application::create(options));
    scene = take(ManagedScene::create(*app));
  }

  std::size_t children() {
    return take(app->tree().inspect(scene->root())).children.size();
  }

  RasterImage image() {
    return take(std::move(take(resources.makeBuffer({1, 1}))).seal());
  }
};

void coldMountRefAndSizing() {
  Fixture fixture;
  auto stream = take(fixture.resources.makeFrameStream());
  ui::Ref<CanvasView> reference;
  std::size_t setups{}, outcomes{};
  auto recipe = ui::canvasView(reference, std::move(stream.consumer),
                               {true,
                                [&](auto) {
                                  ++outcomes;
                                }})
                  .id("video")
                  .width(3)
                  .height(2)
                  .setup([&](ManagedScene &, Node<CanvasView>) -> std::expected<void, ManagedError> {
                    ++setups;

                    return {};
                  });

  check(fixture.children() == 0 && reference.node() == Node<CanvasView>{} && setups == 0,
        "recipe construction mounted a widget or published its reference");
  take(stream.producer.publish(fixture.image()));
  auto node = take(ui::mount(*fixture.scene, std::move(recipe)));

  check(reference.node() == node && setups == 1 && fixture.children() == 1, "complete mount did not publish Ref/setup");
  auto repeated = ui::mount(*fixture.scene, std::move(recipe));

  check(!repeated && std::get<TreeError>(repeated.error().cause) == TreeError::INVALID_ARGUMENT &&
          fixture.children() == 1,
        "single-use recipe remounted or removed its previously mounted node");
  take(fixture.scene->prepare(*fixture.app, {8, 4}));
  const auto viewport = take(CellRect::from({}, {8, 4}));

  take(fixture.app->tree().frame([&] {
    take(layoutTree(fixture.app->tree(), fixture.app->root(), viewport, viewport));
  }));
  check(take(fixture.app->tree().inspect(node)).geometry.local.size() == CellSize{3, 2}, "fluent sizing was ignored");
  check(fixture.renderer->calls == 0 && outcomes == 0, "cold binding performed encoding or delivered an outcome");
  take(fixture.scene->close());
  check(!stream.producer.publish(fixture.image()) && outcomes == 0, "scene close kept source admission or callback");
}

void exactForeignDomainFailure() {
  Fixture fixture;
  auto foreign = take(RasterContext::create());
  auto stream = take(foreign.makeFrameStream());
  ui::Ref<CanvasView> reference;
  auto recipe = ui::canvasView(reference, std::move(stream.consumer));
  auto rejected = ui::mount(*fixture.scene, std::move(recipe));

  check(!rejected && rejected.error().application.has_value() &&
          std::holds_alternative<ApplicationError>(rejected.error().cause),
        "wrong domain lost owning application failure");
  const auto *cause = std::get_if<SceneError>(&rejected.error().application->cause);

  check(cause && cause->kind == SceneErrorKind::RASTER_ERROR &&
          cause->raster_error.kind == RasterErrorKind::INVALID_ARGUMENT &&
          cause->raster_error.phase == RasterErrorPhase::VALIDATE &&
          cause->raster_error.id.domain == foreign.domainId(),
        "wrong domain flattened the exact raster failure");
  check(fixture.children() == 0 && reference.node() == Node<CanvasView>{}, "rejected mount leaked a node or Ref");
}

void laterSiblingFailureRollsBackStream() {
  Fixture fixture;
  auto stream = take(fixture.resources.makeFrameStream());
  ui::Ref<CanvasView> reference;
  std::size_t outcomes{};
  auto recipe =
    ui::column(ui::canvasView(reference, std::move(stream.consumer),
                              {true,
                               [&](auto) {
                                 ++outcomes;
                               }}),
               ui::label("later").setup([](ManagedScene &, Node<Label> node) -> std::expected<void, ManagedError> {
                 return std::unexpected(ManagedError{ManagedPhase::MOUNT, node.id(), TreeError::WOULD_BLOCK});
               }));
  auto failed = ui::mount(*fixture.scene, std::move(recipe));

  check(!failed && std::get<TreeError>(failed.error().cause) == TreeError::WOULD_BLOCK,
        "later sibling did not retain its original failure");
  check(fixture.children() == 0 && reference.node() == Node<CanvasView>{} && outcomes == 0,
        "sibling rollback leaked stream widget, reference or terminal callback");
  check(!stream.producer.publish(fixture.image()), "sibling rollback retained source admission");
}

void discardedRecipeRetiresConsumer() {
  Fixture fixture;
  auto stream = take(fixture.resources.makeFrameStream());

  {
    auto discarded = ui::canvasView(std::move(stream.consumer));

    check(fixture.children() == 0 && fixture.renderer->calls == 0, "discarded cold recipe started work");
  }

  check(!stream.producer.publish(fixture.image()) && fixture.children() == 0, "discarded recipe retained consumer");
}
} // namespace

int main() {
  coldMountRefAndSizing();
  exactForeignDomainFailure();
  laterSiblingFailureRollsBackStream();
  discardedRecipeRetiresConsumer();
  std::cout << "declarative canvas stream regressions passed\n";
}

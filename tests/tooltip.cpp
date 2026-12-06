// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include "support/examples/replay/terminal.hpp"
#include <iostream>
#include <portals/ui.hpp>
#include <source_location>
#include <stdexcept>

namespace {
using namespace portals;

void check(bool value, const char *message, std::source_location at = std::source_location::current()) {
  if (!value) {
    throw std::runtime_error(std::string(message) + " at " + std::to_string(at.line()));
  }
}

template <class T, class E>
T take(std::expected<T, E> result, std::source_location at = std::source_location::current()) {
  if (!result) {
    if constexpr (std::same_as<E, TreeError>) {
      std::cerr << "tree=" << int(result.error()) << '\n';
    } else if constexpr (std::same_as<E, ManagedError>) {
      if (auto cause = std::get_if<TreeError>(&result.error().cause)) {
        std::cerr << "phase=" << int(result.error().phase) << " cause=" << int(*cause) << '\n';
      }
    }
  }
  check(bool(result), "checked failure", at);
  if constexpr (!std::is_void_v<T>) {
    return std::move(*result);
  }
}

struct Fixture {
  SchedulerTime now{};
  std::unique_ptr<Application> app = take(Application::create({}, {[](void *context) noexcept {
                                                                     return *static_cast<SchedulerTime *>(context);
                                                                   },
                                                                   &now}));
  std::unique_ptr<ManagedScene> scene = take(ManagedScene::create(*app));
  CellSize viewport{40, 12};
  std::optional<CellRect> clipping;

  void layout() {
    take(scene->prepare(*app, viewport));
    for (int pass = 0; pass < 3; ++pass) {
      std::optional<LayoutSnapshot> snapshot;
      take(app->tree().frame([&] {
        auto bounds = take(CellRect::from({}, viewport));
        take(layoutTree(app->tree(), app->root(), bounds, clipping.value_or(bounds)));
        snapshot.emplace(take(LayoutSnapshot::capture(app->tree(), scene->root())));
      }));
      (void)take(app->tree().consumeFrameRequest());
      take(scene->prepareViews(*app, *snapshot));
      if (take(app->tree().consumeFrameRequest()) != Invalidation::LAYOUT) {
        return;
      }
    }
    check(false, "layout did not converge");
  }

  SchedulerDispatch advance(SchedulerTime time, std::source_location at = std::source_location::current()) {
    now = time;
    auto dispatched = take(app->scheduler().dispatch());

    take(scene->afterDispatch(*app), at);

    return dispatched;
  }

  void mouse(CellPoint point) {
    InputEvent input = MouseInputEvent{point.x, point.y, MouseButton::NO_BUTTON, MouseAction::MOVE};
    take(scene->input(*app, input));
    take(app->router().dispatch(input));
    take(scene->afterDispatch(*app));
  }

  Node<Widget> layer(Node<Widget> anchor) {
    auto host = anchor;
    auto parent = take(app->tree().inspect(host)).parent;
    while (parent != scene->root()) {
      check(parent != Node<Widget>{}, "anchor belongs to a host");
      host = parent;
      parent = take(app->tree().inspect(host)).parent;
    }
    const auto snapshot = take(app->tree().inspect(host));
    check(snapshot.children.size() == 2, "one body and one passive layer");
    return snapshot.children.back();
  }

  bool visible(Node<Widget> node) {
    return take(app->tree().inspect(node)).visible;
  }
};

void hoverDelayAndCancellation() {
  Fixture f;
  auto anchor = take(ui::mount(*f.scene, ui::label("Hint").tooltip("Unicode \xe7\x95\x8c tooltip")));
  auto layer = f.layer(anchor);
  f.layout();
  auto bounds = take(f.app->tree().inspect(anchor)).geometry.surface;
  f.mouse(bounds.origin());
  f.advance(499);
  check(!f.visible(layer), "hover waits full default delay");
  take(f.app->tree().invalidate(anchor, Invalidation::LAYOUT));
  f.advance(500);
  f.layout();
  check(f.visible(layer), "due tooltip waits through pending layout without failing");
  auto target = take(f.app->tree().inspect(layer));
  check(target.geometry.surface.size() == f.viewport, "structural layer spans host");
  auto panel = take(f.app->tree().inspect(layer)).children.front();
  auto panelGeometry = take(f.app->tree().inspect(panel)).geometry;
  auto hit = take(f.app->router().hitTest(panelGeometry.surface.origin()));
  check(hit != panel && hit != layer, "tooltip is transparent to input");
  f.mouse({39, 11});
  check(!f.visible(layer), "leave cancels visible tooltip");
  f.layout();
  f.mouse(bounds.origin());
  f.advance(700);
  f.mouse({39, 11});
  f.advance(1200);
  check(!f.visible(layer), "leave cancels pending timer");
  f.mouse(bounds.origin());
  take(f.app->tree().setEnabled(anchor, false));
  f.advance(2000);
  check(!f.visible(layer), "disabled anchor cancels pending timer");
  take(f.scene->remove(anchor));
  f.advance(3000);
  check(!f.app->tree().inspect(layer), "removed anchor retires auxiliary layer");
}

void focusOverlapAndIdle() {
  Fixture f;
  int clicks{};
  ui::Ref<Button> anchorRef, other;

  take(ui::mount(*f.scene,
                 ui::vbox(ui::button(anchorRef, "Save")
                            .onClick([&] {
                              ++clicks;
                            })
                            .tooltip("Write changes", {.delay = std::chrono::milliseconds(20), .maximumWidth = 12}),
                          ui::button(other, "Other").onClick([&] {
                            ++clicks;
                          }))));

  const auto anchor = anchorRef.node();
  auto layer = f.layer(anchor);
  f.layout();
  take(f.scene->focus(anchor));
  take(f.scene->afterDispatch(*f.app));
  f.advance(10);
  auto point = take(f.app->tree().inspect(anchor)).geometry.surface.origin();
  f.mouse(point);
  f.advance(20);
  f.layout();
  check(f.visible(layer), "overlapping hover does not reset focus delay");
  check(clicks == 0, "showing a tooltip never activates its anchor");
  check(take(f.app->router().focused()) == Node<Widget>(anchor), "tooltip never steals focus");
  f.mouse({39, 11});
  check(f.visible(layer), "focus keeps tooltip visible after pointer leave");
  take(f.scene->focus(other.node()));
  take(f.scene->afterDispatch(*f.app));
  check(!f.visible(layer), "combined blur and leave dismiss");
  f.layout();
  (void)take(f.app->tree().consumeFrameRequest());
  f.advance(1000);
  check(take(f.app->tree().consumeFrameRequest()) == Invalidation::NONE, "idle tooltip requests no redraw");
  take(f.scene->close());
  f.advance(2000);
}

void resourceAndClipping() {
  Fixture f;
  auto body = take(ui::mount(*f.scene, ui::resource(R"scene(
    VBox {
      Spacing { cells=9 }
      Label#help { text="Help" tooltip="Long plain Unicode explanation with whole grapheme wrapping" }
    }
  )scene")));
  auto anchor = take(f.app->tree().inspect(body)).children.back();
  auto layer = f.layer(anchor);
  f.layout();
  auto point = take(f.app->tree().inspect(anchor)).geometry.surface.origin();
  f.mouse(point);
  f.advance(500);
  f.layout();
  check(f.visible(layer), "loaded scalar property uses ordinary hover");
  auto panel = take(f.app->tree().inspect(layer)).children.front();
  auto geometry = take(f.app->tree().inspect(panel)).geometry;
  check(geometry.surface.origin().y < point.y, "panel prefers above when below has insufficient space");
  check(geometry.surface.intersection(geometry.clip) == geometry.surface, "panel stays within host clip");
  f.viewport = {12, 12};
  f.layout();
  geometry = take(f.app->tree().inspect(panel)).geometry;
  check(geometry.surface.size().width <= 12, "resize clamps panel width to host");
  check(geometry.surface.intersection(geometry.clip) == geometry.surface, "resized panel is clipped to host");
  take(f.app->tree().setVisible(body, false));
  f.advance(600);
  check(!f.visible(layer), "ancestor hide cancels tooltip");
}

void decoderHover() {
  auto decoder = take(InputDecoder::create());
  auto step = take(decoder.next("\x1b[<35;3;4M", 0));
  check(step.event.has_value(), "SGR hover is decoded");
  const auto *mouse = std::get_if<MouseInputEvent>(&*step.event);
  check(mouse && mouse->action == MouseAction::MOVE && mouse->button == MouseButton::NO_BUTTON && mouse->column == 2 &&
          mouse->row == 3,
        "unbuttoned hover retains cell coordinates");
}

void unusedAndEmpty() {
  Fixture f;
  auto plain = take(ui::mount(*f.scene, ui::label("Plain")));
  check(take(f.app->tree().inspect(plain)).parent == f.scene->root(), "unused control has no host wrapper");
  auto empty = take(ui::mount(*f.scene, ui::label("Empty").tooltip("Old").tooltip("")));
  check(take(f.app->tree().inspect(empty)).parent == f.scene->root(), "empty modifier does not request a host");
  check(!f.scene->requiresHoverMotion() && !f.scene->requiresPointerMotion(), "unused scene keeps native tracking");
}

void clippedFocusedAnchor() {
  Fixture f;
  int clicks{};
  auto anchor = take(ui::mount(*f.scene, ui::button("Save", [&] {
                                           ++clicks;
                                         }).tooltip("Clipped hint")));
  auto layer = f.layer(anchor);

  f.layout();
  take(f.scene->focus(anchor));
  take(f.scene->afterDispatch(*f.app));
  f.clipping = take(CellRect::from({50, 50}, {1, 1}));
  f.layout();

  check(take(f.app->tree().inspect(anchor)).geometry.valid, "clipped anchor has fresh geometry");
  f.advance(500);
  check(!f.visible(layer), "fully clipped focused anchor suppresses due tooltip");
  check(take(f.app->router().focused()) == Node<Widget>(anchor), "clipping never steals anchor focus");
  check(f.advance(1000).timers == 0, "suppression does not rearm timers or spin");
  check(take(f.app->tree().consumeFrameRequest()) == Invalidation::NONE, "suppressed tooltip requests no redraw");

  f.clipping.reset();
  f.layout();
  check(f.visible(layer), "a fresh visible layout displays the already due hint");
  f.advance(1001);
  check(take(f.app->tree().consumeFrameRequest()) == Invalidation::NONE, "visible due hint stays idle");
}

void dialogAnchorAndCancellation() {
  Fixture f;
  ui::Ref<Dialog> dialog;
  ui::Ref<Button> anchor;
  int clicks{};

  auto host = take(ui::mount(
    *f.scene, ui::overlayHost(ui::label("Body"),
                              ui::dialog(dialog, "Settings",
                                         ui::button(anchor, "Save")
                                           .onClick([&] {
                                             ++clicks;
                                           })
                                           .tooltip("Dialog hint", {.delay = std::chrono::milliseconds(20)})))));
  auto children = take(f.app->tree().inspect(host)).children;
  check(children.size() == 3, "host retains body, ordinary dialog and passive hint");
  auto layer = children.back();

  check(!f.scene->dialogAnchor(dialog.node(), anchor.node(), DialogPlacement::BELOW_START),
        "ordinary dialog keeps its body-only anchor invariant");
  f.layout();
  take(f.scene->openDialog(dialog.node()));
  f.layout();
  f.advance(20);
  f.layout();
  check(f.visible(layer), "dialog-contained focused anchor shows its hint");
  check(take(f.app->tree().inspect(host)).children.back() == layer, "passive hint paints above active modal");
  check(take(f.app->router().focused()) == Node<Widget>(anchor.node()), "modal hint preserves actual focus");

  take(f.scene->dismissDialog(dialog.node()));
  f.advance(21);
  check(!f.visible(layer), "owner dialog dismissal cancels its visible hint");
  take(f.scene->openDialog(dialog.node()));
  f.layout();
  f.advance(41);
  f.layout();
  check(f.visible(layer), "owner dialog can show its retained hint again");
  take(f.scene->remove(dialog.node()));
  check(!f.app->tree().inspect(layer), "removing owner dialog removes external passive sibling");
  f.advance(1000);
}

void backgroundHintAfterModalRevocation() {
  for (const bool hideModal : {true, false}) {
    Fixture f;
    ui::Ref<Dialog> dialog;
    ui::Ref<Button> background;
    ui::Ref<Button> modalAction;
    int backgroundClicks{};
    int modalClicks{};

    auto host = take(ui::mount(
      *f.scene,
      ui::overlayHost(ui::column(ui::label("Background information").tooltip("Uninterested background hint"),
                                 ui::button(background, "Background")
                                   .onClick([&] {
                                     ++backgroundClicks;
                                   })
                                   .tooltip("Background action hint", {.delay = std::chrono::milliseconds(20)})),
                      ui::dialog(dialog, "Settings", ui::button(modalAction, "Modal action").onClick([&] {
                        ++modalClicks;
                      })))));
    const auto body = take(f.app->tree().inspect(host)).children.front();
    const auto hintVisible = [&] {
      for (auto layer : take(f.app->tree().inspect(host)).children) {
        if (layer != body && layer != Node<Widget>(dialog.node()) && f.visible(layer)) {
          return true;
        }
      }

      return false;
    };

    f.layout();
    take(f.scene->focus(background.node()));
    take(f.scene->afterDispatch(*f.app));
    take(f.scene->openDialog(dialog.node()));
    f.layout();
    check(take(f.scene->dialogOpened(dialog.node())), "ordinary modal opens before raw revocation");
    check(take(f.app->router().focused()) == Node<Widget>(modalAction.node()), "modal owns focus while open");

    if (hideModal) {
      take(f.app->tree().setVisible(dialog.node(), false));
    } else {
      take(f.app->tree().setEnabled(dialog.node(), false));
    }

    f.advance(10);
    check(!take(f.scene->dialogOpened(dialog.node())), "tooltip service normalizes the revoked ordinary modal");
    check(take(f.app->router().focused()) == Node<Widget>(background.node()),
          "revoked modal restores eligible background focus");

    InputEvent activate = KeyEvent{InputKey::ENTER};

    take(f.scene->input(*f.app, activate));
    take(f.app->router().dispatch(activate));
    take(f.scene->afterDispatch(*f.app));
    check(backgroundClicks == 1 && modalClicks == 0, "input routes to background after modal revocation");
    f.layout();
    check(!hintVisible(), "background hint remains delayed after focus restoration");
    f.advance(100);
    f.layout();
    check(hintVisible(), "restored background action shows its delayed hint");
    check(take(f.app->router().focused()) == Node<Widget>(background.node()), "hint preserves background focus");

    take(f.app->tree().setEnabled(background.node(), false));
    f.advance(101);
    f.layout();
    check(!hintVisible(), "disabling the restored action cancels its visible hint");
  }
}

void factoryTooltipAndSourceErrors() {
  for (const int property : {0, 1, 2}) {
    Fixture f;
    ui::SceneResourceOptions options;
    int calls{};

    take(options.registry.add<Button>("Hinted", [&](ui::SceneResourceArguments) {
      ++calls;
      return ui::button("Hinted").tooltip("Factory hint");
    }));

    const auto source = property == 0   ? "Hinted {}"
                        : property == 1 ? "Hinted { tooltip=\"Override\" }"
                                        : "Hinted { tooltip=\"\" }";
    auto anchor = take(ui::mount(*f.scene, ui::resource(source, options)));
    check(calls == 1, "actual resource factory is invoked once");

    if (property == 2) {
      check(!f.scene->requiresHoverMotion(), "empty resource property clears a factory hint");
      continue;
    }

    auto layer = f.layer(anchor);
    f.layout();
    f.mouse(take(f.app->tree().inspect(anchor)).geometry.surface.origin());
    f.advance(500);
    f.layout();
    check(f.visible(layer), "actual factory hint receives an automatic host");
  }

  Fixture f;
  constexpr std::string_view SOURCE = R"scene(VBox {
    Label { text="First" tooltip="First hint" }
    Label { text="Second" tooltip="Second hint" }
  })scene";
  auto result = ui::mount(*f.scene, ui::overlayHost(OverlayHostOptions{.maxLayers = 1}, ui::resource(SOURCE)));

  check(!result && std::get<TreeError>(result.error().cause) == TreeError::NODE_LIMIT,
        "second loaded tooltip preserves typed layer-budget failure");
  auto origin = result.error().sceneResource;
  check(origin && origin->propertyPath && *origin->propertyPath == "Label.tooltip" &&
          origin->offset == SOURCE.rfind("tooltip") && origin->line == 3,
        "tooltip finalizer failure retains exact loaded property origin");
  check(take(f.app->tree().inspect(f.scene->root())).children.empty(), "failed loaded hints roll back whole mount");
}

void factoryTooltipSiblings() {
  for (const bool explicitHost : {false, true}) {
    Fixture f;
    ui::SceneResourceOptions options;
    ui::Ref<Column> body;
    int calls{};

    take(options.registry.add<Button>("Hinted", [&](ui::SceneResourceArguments) {
      ++calls;
      return ui::button("Hinted").tooltip("Factory hint");
    }));

    auto recipe = ui::vbox(ui::resource("Hinted {}", options), ui::resource("Hinted {}", options)).reference(body);

    if (explicitHost) {
      take(ui::mount(*f.scene, ui::overlayHost(std::move(recipe))));
    } else {
      take(ui::mount(*f.scene, std::move(recipe)));
    }

    check(calls == 2, "sibling resource factories run exactly once per actual recipe");
    check(take(f.app->tree().inspect(f.scene->root())).children.size() == 1, "siblings share one scene-level host");
    auto host = take(f.app->tree().inspect(body.node())).parent;
    check(take(f.app->tree().inspect(host)).children.size() == 3, "shared host retains both passive layers");
    f.layout();
  }
}

void lateHoverRequestPreservesPartialInput() {
  for (const bool paste : {false, true}) {
    class HoverTerminal final : public example::ReplayTerminal {
    public:
      explicit HoverTerminal(bool paste)
          : ReplayTerminal({{10, paste ? "\x1b[200~hello" : "\x1b[", {}},
                            {20, paste ? "\x1b[201~" : "A", {}},
                            {30, "z", {}},
                            {40, "\x1b[?1003;2$y", {}}},
                           100, {40, 12}) {
      }

      std::expected<bool, TerminalError> enableHoverMotion() override {
        requestTimes.push_back(clock().read(clock().context));
        return ++requests > 1;
      }

      int requests{};
      std::vector<SchedulerTime> requestTimes;
    } terminal(paste);

    ApplicationOptions inputPolicy;
    inputPolicy.input.max_digits = 4;
    inputPolicy.input.max_parameters = 2;
    inputPolicy.input.max_sequence_bytes = 32;
    auto app = take(Application::create(inputPolicy, terminal.clock()));
    auto owner = take(ManagedScene::create(*app));
    auto host = take(owner->emplace<OverlayHost>(owner->root()));
    auto anchor = take(owner->emplace<Label>(host, take(GraphemeText::from("Late hint"))));
    take(owner->overlayHost(host, anchor));

    class LateScene final : public ApplicationScene {
    public:
      LateScene(ManagedScene &owner, Node<Widget> anchor) : owner_(owner), anchor_(anchor) {
      }

      bool requiresHoverMotion() const noexcept override {
        return owner_.requiresHoverMotion();
      }

      bool usesPreparedLayout() const noexcept override {
        return owner_.usesPreparedLayout();
      }

      std::expected<void, TreeError> prepare(Application &app, CellSize size) override {
        return owner_.prepare(app, size);
      }

      std::expected<void, TreeError> prepareViews(Application &app, const LayoutSnapshot &snapshot) override {
        return owner_.prepareViews(app, snapshot);
      }

      std::expected<bool, TreeError> input(Application &app, const InputEvent &event) override {
        if (const auto *key = std::get_if<KeyEvent>(&event); key && key->key == InputKey::UP) {
          ++upKeys;
        }
        if (const auto *value = std::get_if<PasteInputEvent>(&event); value && value->bytes == "hello") {
          ++pastes;
        }
        if (std::holds_alternative<InputIssue>(event)) {
          ++issues;
        }
        return owner_.input(app, event);
      }

      std::expected<void, TreeError> afterDispatch(Application &app) override {
        auto serviced = owner_.afterDispatch(app);
        if (!serviced) {
          return serviced;
        }
        if (!attached && app.now() >= 10) {
          auto result = owner_.tooltip(anchor_, "Attached after native startup");
          if (!result) {
            return std::unexpected(std::get<TreeError>(result.error().cause));
          }
          attached = true;
        }
        return {};
      }

      void stop(Application &app) override {
        owner_.stop(app);
      }

      bool attached{};
      int upKeys{}, pastes{}, issues{};

    private:
      ManagedScene &owner_;
      Node<Widget> anchor_;
    } scene(*owner, anchor);

    check(!scene.requiresHoverMotion(), "initial scene has no hover requirement");
    take(app->run(scene, terminal));
    check(scene.attached && scene.upKeys == (paste ? 0 : 1) && scene.pastes == (paste ? 1 : 0),
          "late registration preserves partial CSI and paste input");
    check(scene.issues == 1, "late hover preserves configured decoder report policy and narrow digit budget");
    check(terminal.requests == 2 && terminal.requestTimes.front() >= 10,
          "hover request preserves partial input and retries the pending transport once");
    check(terminal.closed, "late request fixture closes its transport");
  }
}

void nestedDueTooltipsRun(std::size_t hintCount = 4) {
  example::ReplayTerminal terminal({{10, "\t", {}}, {700, "\x1b[21~", {}}}, 1000, {40, 12});
  ApplicationOptions options;
  check(options.maxPreparationPasses == 3, "regression uses the default preparation budget");

  auto app = take(Application::create(options, terminal.clock()));
  auto owner = take(ManagedScene::create(*app));
  ui::Ref<Button> leaf;
  auto recipe = ui::column(ui::button(leaf, "Leaf")
                             .onClick([] {
                             })
                             .tooltip("Leaf hint"))
                  .tooltip("Inner hint");

  for (std::size_t depth = 2; depth < hintCount; ++depth) {
    recipe = ui::column(std::move(recipe)).tooltip("Ancestor hint");
  }

  auto body = take(ui::mount(*owner, std::move(recipe)));
  auto host = take(app->tree().inspect(body)).parent;
  std::size_t visibleHints{};
  bool quit{};

  take(owner->onKey(ui::key(InputKey::F10), [&] {
    auto layers = take(app->tree().inspect(host)).children;
    check(layers.size() == hintCount + 1, "all nested hints share one automatic host");
    check(take(app->router().focused()) == Node<Widget>(leaf.node()), "passive hints preserve leaf focus");

    for (auto layer : layers) {
      if (layer != Node<Widget>(body) && take(app->tree().inspect(layer)).visible) {
        ++visibleHints;
      }
    }

    quit = true;
    app->requestStop();
  }));

  auto result = app->run(*owner, terminal);
  check(terminal.closed, "nested tooltip run restores its transport after success or failure");
  if (!result) {
    if (const auto *cause = std::get_if<TreeError>(&result.error().cause)) {
      std::cerr << "nested tooltip run tree=" << int(*cause) << '\n';
    }
  }
  check(bool(result), "concurrent nested hints converge within default Application preparation budget");
  check(quit && visibleHints == hintCount, "every ancestor hint appears before orderly F10 quit");
}

void invalidAndManual() {
  Fixture f;
  auto host = take(f.scene->emplace<OverlayHost>(f.scene->root()));
  auto anchor = take(f.scene->emplace<Label>(host, take(GraphemeText::from("Help"))));
  take(f.scene->overlayHost(host, anchor));
  check(!f.scene->tooltip(anchor, "bad", {.maximumWidth = 0}), "invalid width rejected");
  auto invalid = f.scene->tooltip(anchor, std::string_view("\xff", 1));
  check(!invalid && invalid.error().text && invalid.error().text->kind == TextErrorKind::INVALID_UTF8,
        "invalid UTF-8 preserves original typed text error");
  take(f.scene->tooltip(anchor, "Manual tooltip"));
  check(!f.scene->tooltip(anchor, "Duplicate"), "duplicate preserves original attachment");
  f.layout();
  f.mouse(take(f.app->tree().inspect(anchor)).geometry.surface.origin());
  f.advance(500);
  f.layout();
  check(f.visible(f.layer(anchor)), "manual binding has ordinary hover behavior");

  take(f.scene->theme(take(parsePssDocument("Tooltip { bold: true; }")).sheet));
  f.layout();

  auto panel = take(f.app->tree().inspect(f.layer(anchor))).children.front();
  bool styled{};

  take(f.app->tree().read(panel, [&](const Widget &widget) {
    styled = widget.computedStyle() && widget.computedStyle()->normal.bold;
  }));
  check(styled, "natural Tooltip selector participates in the existing theme cascade");
}
} // namespace

int main(int argc, char **argv) {
  try {
    if (argc == 2 && std::string_view(argv[1]) == "--nested-due") {
      nestedDueTooltipsRun();
      nestedDueTooltipsRun(8);
      return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--resource-siblings") {
      factoryTooltipSiblings();
      return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--decoder-limits") {
      lateHoverRequestPreservesPartialInput();
      return 0;
    }
    nestedDueTooltipsRun();
    nestedDueTooltipsRun(8);
    hoverDelayAndCancellation();
    focusOverlapAndIdle();
    invalidAndManual();
    lateHoverRequestPreservesPartialInput();
    clippedFocusedAnchor();
    dialogAnchorAndCancellation();
    backgroundHintAfterModalRevocation();
    factoryTooltipAndSourceErrors();
    factoryTooltipSiblings();
    unusedAndEmpty();
    resourceAndClipping();
    decoderHover();
    std::cout << "tooltip: passed\n";
  } catch (const std::exception &failure) {
    std::cerr << failure.what() << '\n';
    return 1;
  }
}

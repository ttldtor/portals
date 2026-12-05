// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/background.hpp>
#include <portals/theme_selector.hpp>
#include <portals/ui_style.hpp>

#include "support/managed_text_fixture.hpp"

namespace {
constexpr CellSize SELECTOR_VIEWPORT{80, 24};

StyleSheet theme() {
  StyleRule rule;
  rule.declarations.foreground = RgbColor{220, 10, 10};
  return {.rules = {rule}};
}

void prepareSelector(ManagedScene &managed, Application &app, CellSize size) {
  take(managed.prepare(app, size));
  for (std::size_t pass = 0; pass < ApplicationOptions{}.maxPreparationPasses; ++pass) {
    std::optional<LayoutSnapshot> layout;

    take(app.tree().frame([&] {
      const auto bounds = take(CellRect::from({0, 0}, size));

      take(layoutTree(app.tree(), take(app.tree().root()), bounds, bounds));
      layout = take(LayoutSnapshot::capture(app.tree(), managed.root(), LayoutSnapshotProfile::GEOMETRY));
    }));
    take(app.tree().consumeFrameRequest());
    take(managed.prepareViews(app, *layout));
    if (take(app.tree().consumeFrameRequest()) != Invalidation::LAYOUT) {
      take(managed.completedLayout(app));

      return;
    }
  }
  check(false, "selector layout converges within existing runner budget");
}

struct SelectorFixture {
  ui::Ref<ThemeSelector> selector;
  ui::Ref<Dialog> view;
  ui::Ref<Button> opener;
  ManagedScene *managed{};
  Application *app{};
  std::size_t factories{};
  std::function<void()> otherFactory;
  ui::Scene scene;

  explicit SelectorFixture(ui::ThemeSelectorOptions options = {}, const std::optional<std::string> &initialId = {})
      : scene(ui::scene(ui::button(opener, "Open",
                                   [reference = selector] {
                                     return reference.open();
                                   }),
                        ui::themeSelector(selector,
                                          ui::ThemeSelectorCatalog{.choices = {{"red", "Red 🙂é界",
                                                                                [this] {
                                                                                  ++factories;

                                                                                  return theme();
                                                                                },
                                                                                TextValue("Unicode catalog preview")},
                                                                               {"other", "Other",
                                                                                [this] {
                                                                                  if (otherFactory) {
                                                                                    otherFactory();
                                                                                  }

                                                                                  return theme();
                                                                                },
                                                                                TextValue("Alternative preview")}},
                                                                   .initialId = initialId},
                                          options)
                          .reference(view))) {
    scene.configure([this](ManagedScene &owner, Application &application) {
      managed = &owner;
      app = &application;
    });
    take(scene.prepareChecked());
    prepare();
  }

  void prepare(CellSize size = SELECTOR_VIEWPORT) {
    prepareSelector(*managed, *app, size);
  }

  Node<Widget> button(Node<Widget> root, std::string_view caption) {
    Node<Widget> result;
    take(app->tree().read(root, [&](const Widget &widget) {
      const auto *value = dynamic_cast<const Button *>(&widget);
      if (value && value->text().bytes() == caption) {
        result = root;
      }
    }));
    if (result != Node<Widget>{}) {
      return result;
    }
    for (auto child : take(app->tree().inspect(root)).children) {
      result = button(child, caption);
      if (result != Node<Widget>{}) {
        return result;
      }
    }
    return {};
  }

  void choose(std::string_view caption) {
    const auto node = button(view.node(), caption);
    check(node != Node<Widget>{}, "choice exists");
    take(app->router().invoke(node, {Action::ACTIVATE}));
  }

  bool open() {
    return take(app->tree().inspect(view.node())).visible;
  }
};

void canonicalReferences() {
  ui::Ref<ThemeSelector> cold;
  auto coldCopy = cold;
  auto coldMoved = std::move(coldCopy);

  check(treeCause(coldCopy.open().error(), TreeError::CLOSED), "moved-from selector reference remains closed");
  check(treeCause(coldMoved.open().error(), TreeError::CLOSED) && !take(coldMoved.lastApply()),
        "canonical cold selector preserves checked commands and empty owning metadata");

  {
    ui::ThemeSelectionRef missingModel;
    auto failed = ui::scene(ui::overlayHost(ui::label("Body"), ui::themeSelector(cold, missingModel)));

    check(!failed.prepareChecked(), "selector without installed model fails its existing attachment contract");
  }

  check(treeCause(cold.open().error(), TreeError::CLOSED) && !take(cold.lastApply()),
        "failed attachment publishes no canonical selector identity");

  SelectorFixture f;
  ui::ThemeSelectorRef legacy = f.selector;
  const auto before = allocationTest::count;
  ui::Ref<ThemeSelector> adapted(legacy);
  auto copied = adapted;
  auto moved = std::move(copied);

  check(allocationTest::count == before, "selector adaptation and reference copies add no identity allocation");

  std::optional<ManagedError> foreign;
  std::thread worker([&] {
    const auto result = moved.lastApply();

    if (!result) {
      foreign = result.error();
    }
  });

  worker.join();
  check(foreign && treeCause(*foreign, TreeError::WRONG_THREAD), "canonical selector rejects foreign metadata access");
  take(moved.open());
  f.choose("Red 🙂é界");
  take(adapted.apply());

  const auto outcome = take(legacy.lastApply());

  check(outcome && take(f.selector.lastApply()) == outcome && take(moved.lastApply()) == outcome,
        "legacy and canonical handles share one completed Apply identity");
  take(f.scene.close());
  check(take(moved.lastApply()) == outcome && !moved.open(),
        "retired canonical selector retains owning metadata without reviving the view");
}

void lifecycleAndAdmission() {
  ui::ThemeSelectorRef cold;
  check(treeCause(cold.open().error(), TreeError::CLOSED) && !take(cold.lastApply()), "cold checked identity");
  SelectorFixture f;
  take(f.selector.open());
  check(f.open() && f.factories == 0, "open invokes no theme factory");
  f.choose("Red 🙂é界");
  check(f.factories == 1 && take(f.selector.snapshot())->previewedId == "red", "row previews once");
  take(f.selector.closeKeepingPreview());
  check(!f.open() && take(f.selector.snapshot())->status == ui::ThemeSelectionStatus::ACTIVE, "keep closes only view");
  f.prepare();
  take(f.selector.open());
  take(f.selector.apply());
  auto first = take(f.selector.lastApply());
  check(first && first->committedId == "red" && first->closeDisposition == ui::ThemeSelectorCloseDisposition::CLOSED,
        "apply publishes completed owning outcome");
  f.prepare();
  take(f.selector.open());
  check(!f.selector.apply() && take(f.selector.lastApply()) == first,
        "reopen does not infer current choice from history");
  f.choose("Red 🙂é界");
  take(f.selector.preview("other"));
  check(!f.selector.apply() && take(f.selector.snapshot())->previewedId == "other" &&
          take(f.selector.lastApply()) == first,
        "selected ID guard preserves independent model preview");
  take(f.selector.cancel());
  allocationTest::remaining = 0;
  auto retained = f.selector.lastApply();
  allocationTest::remaining = -1;
  check(retained && *retained == first, "completed metadata read allocates nothing");
  take(f.scene.close());
  check(take(f.selector.lastApply()) == first && !f.selector.open(), "retired view retains owning history");
}

void routedCancelAndSupersession() {
  SelectorFixture f;
  take(f.selector.open());
  f.prepare();
  take(f.app->router().dispatch(KeyEvent{InputKey::DOWN}));
  check(f.factories == 1, "routed navigation previews exactly once");
  take(f.managed->theme(theme()));
  f.prepare();
  const auto apply = f.button(f.view.node(), "Apply");
  check(!take(f.app->tree().inspect(apply)).enabled, "equal external authority disables Apply without polling");
  auto cancelled = f.selector.cancel();
  const auto *style = !cancelled ? std::get_if<StyleError>(&cancelled.error().cause) : nullptr;
  check(style && style->cause == TreeError::INVALID_ARGUMENT && f.open(), "superseded cancel cannot hide conflict");
  take(f.selector.closeKeepingPreview());
  check(!f.open(), "explicit recovery closes conflict view");
  f.prepare();
  take(f.app->tree().consumeFrameRequest());
  take(f.managed->theme(theme()));
  check(take(f.app->tree().consumeFrameRequest()) == Invalidation::NONE, "closed equal authority only latches dirty");
  take(f.selector.open());
  f.choose("Other");
  take(f.app->router().dispatch(KeyEvent{InputKey::ESCAPE}));
  check(!f.open() && take(f.selector.snapshot())->status == ui::ThemeSelectionStatus::IDLE,
        "routed Escape restores before ordinary dismissal");
  f.prepare({2, 2});
  check(treeCause(f.selector.open().error(), TreeError::INVALID_GEOMETRY) && !f.open(),
        "tiny unusable geometry rejects before modal publication");
}

void callbackAndCloseOutcome() {
  ui::ThemeSelectorRef reference;
  std::size_t delivered{};
  ManagedError failure{ManagedPhase::STYLE,
                       {},
                       StyleError{.cause = TreeError::INVALID_ARGUMENT, .message = "application callback"},
                       {},
                       TreeError::CLOSED};
  failure.operation = "save-theme";
  ui::ThemeSelectorOptions options;
  options.onCommitted = [&](std::string_view id) -> std::expected<void, ManagedError> {
    ++delivered;
    check(id == "red" && treeCause(reference.apply().error(), TreeError::WOULD_BLOCK), "callback reentry rejected");
    check(!take(reference.lastApply()), "callback sees previous completed result only");
    return std::unexpected(failure);
  };
  SelectorFixture f(options);
  reference = f.selector;
  take(f.managed->onDismiss(f.view.node(), [](DialogDismissReason) -> std::expected<void, TreeError> {
    return std::unexpected(TreeError::CALLBACK_FAILED);
  }));
  take(f.selector.open());
  f.choose("Red 🙂é界");
  const auto applied = f.selector.apply();
  auto outcome = take(f.selector.lastApply());
  check(!applied && applied.error().operation == failure.operation && delivered == 1 && !f.open(),
        "callback failure does not skip published close");
  check(outcome && outcome->callbackError && outcome->callbackError->cleanup == TreeError::CLOSED &&
          outcome->callbackError->operation == failure.operation && outcome->closeError &&
          treeCause(*outcome->closeError, TreeError::CALLBACK_FAILED) &&
          outcome->closeDisposition == ui::ThemeSelectorCloseDisposition::CLOSED,
        "two complete independent errors and actual close retained");
  check(!f.selector.apply() && delivered == 1 && take(f.selector.lastApply()) == outcome, "delivery cannot repeat");
}

void outcomeAllocationAndRetirement() {
  std::size_t calls{};
  SelectorFixture *owner{};
  ui::ThemeSelectorOptions options;
  options.onCommitted = [&](std::string_view) -> std::expected<void, ManagedError> {
    ++calls;
    take(owner->managed->remove(owner->view.node()));
    return {};
  };
  SelectorFixture f(options);
  owner = &f;
  take(f.selector.open());
  f.choose("Red 🙂é界");
  allocationTest::remaining = 0;
  const auto failed = f.selector.apply();
  allocationTest::remaining = -1;
  check(!failed && treeCause(failed.error(), TreeError::NO_MEMORY) && !take(f.selector.lastApply()) && calls == 0 &&
          take(f.selector.snapshot())->status == ui::ThemeSelectionStatus::ACTIVE,
        "new outcome allocation fails before model commit or callback");
  take(f.selector.apply());
  auto outcome = take(f.selector.lastApply());
  check(calls == 1 && outcome && outcome->closeDisposition == ui::ThemeSelectorCloseDisposition::RETIRED,
        "callback self-removal pins completed metadata without stale close");
}

void stagedOpenAndCloseFailure() {
  SelectorFixture f;
  allocationTest::remaining = 0;
  const auto failedOpen = f.selector.open();
  allocationTest::remaining = -1;
  check(!failedOpen && treeCause(failedOpen.error(), TreeError::NO_MEMORY) && !f.open(),
        "prepublication open failure leaves closed identity retryable");
  take(f.selector.open());
  take(f.selector.closeKeepingPreview());

  std::size_t calls{};
  ui::ThemeSelectorOptions options;
  options.onCommitted = [&](std::string_view) -> std::expected<void, ManagedError> {
    ++calls;
    allocationTest::remaining = 0;
    return {};
  };
  SelectorFixture second(options);
  take(second.selector.open());
  second.choose("Red 🙂é界");
  const auto result = second.selector.apply();
  allocationTest::remaining = -1;
  const auto outcome = take(second.selector.lastApply());
  check(!result && treeCause(result.error(), TreeError::NO_MEMORY) && calls == 1 && second.open() && outcome &&
          outcome->closeError && !outcome->callbackError &&
          outcome->closeDisposition == ui::ThemeSelectorCloseDisposition::OPEN &&
          take(second.selector.snapshot())->status == ui::ThemeSelectionStatus::IDLE,
        "committed delivery survives independent prepublication close allocation failure");
  take(second.selector.closeKeepingPreview());
  check(!second.open() && calls == 1 && take(second.selector.lastApply()) == outcome,
        "explicit close retry cannot replay commit or delivery");
}

void pointerAndNarrowReveal() {
  SelectorFixture f;
  take(f.managed->focus(f.opener.node()));
  f.prepare({12, 11});
  take(f.selector.open());
  f.prepare({12, 11});
  take(f.app->router().dispatch(KeyEvent{InputKey::END}));
  f.prepare({12, 11});
  const auto other = f.button(f.view.node(), "Other");
  const auto geometry = take(f.app->tree().inspect(other)).geometry;
  if (geometry.surface.intersection(geometry.clip).empty()) {
    std::cerr << "narrow other surface=" << geometry.surface.origin().x << ',' << geometry.surface.origin().y << ' '
              << geometry.surface.size().width << 'x' << geometry.surface.size().height
              << " clip=" << geometry.clip.origin().x << ',' << geometry.clip.origin().y << ' '
              << geometry.clip.size().width << 'x' << geometry.clip.size().height << " valid=" << geometry.valid
              << " preview=" << take(f.selector.snapshot())->previewedId.value_or("none") << '\n';
  }
  check(geometry.valid && !geometry.surface.intersection(geometry.clip).empty() &&
          take(f.selector.snapshot())->previewedId == "other",
        "narrow viewport reveals navigated row through existing ScrollArea");
  f.prepare();
  const auto red = f.button(f.view.node(), "Red 🙂é界");
  const auto rectangle = take(f.app->tree().inspect(red)).geometry;
  const auto point = rectangle.surface.intersection(rectangle.clip).origin();
  take(f.app->router().dispatch(MouseInputEvent{point.x, point.y, MouseButton::LEFT, MouseAction::PRESS}));
  check(f.factories == 1 && take(f.selector.snapshot())->previewedId == "red",
        "pointer and keyboard share one preview path");
  take(f.app->router().dispatch(MouseInputEvent{0, 0, MouseButton::LEFT, MouseAction::PRESS}));
  check(!f.open() && take(f.selector.snapshot())->status == ui::ThemeSelectionStatus::IDLE &&
          take(f.app->router().focused()) == f.opener.node(),
        "outside exact panel cancels before close and returns focus");
}

void interactiveReportsAndObserverRetirement() {
  ManagedError original{ManagedPhase::STYLE, {}, StyleError{.message = "callback"}, {}, TreeError::STALE_NODE};
  ui::ThemeSelectorOptions options;
  options.onCommitted = [original](std::string_view) -> std::expected<void, ManagedError> {
    return std::unexpected(original);
  };
  SelectorFixture f(options);
  take(f.managed->onDismiss(f.view.node(), [](DialogDismissReason) -> std::expected<void, TreeError> {
    return std::unexpected(TreeError::CALLBACK_FAILED);
  }));
  std::size_t reports{};
  take(f.managed->onError([&](const ManagedDiagnostic &diagnostic) {
    ++reports;
    const auto outcome = take(f.selector.lastApply());
    check(outcome && outcome->callbackError && outcome->closeError, "both errors published before observer");
    check(diagnostic.error.phase == ManagedPhase::STYLE && diagnostic.error.cleanup == TreeError::STALE_NODE,
          "callback error reported first with its independent cleanup intact");
    check(treeCause(f.selector.cancel().error(), TreeError::WOULD_BLOCK),
          "observer cannot reenter selector transition");
    take(f.app->tree().remove(f.view.node()));
  }));
  take(f.selector.open());
  f.choose("Red 🙂é界");
  f.prepare();
  f.choose("Apply");
  const auto outcome = take(f.selector.lastApply());
  check(reports == 1 && outcome && outcome->callbackError && outcome->closeError && bool(f.scene.checked()),
        "report-only observer retirement skips stale second report without losing completed errors");
}

void shortcutRetirementDuringProjectionOom() {
  SelectorFixture f;
  auto old = take(f.managed->keyBindings());
  check(old.bindings.size() == 1 && old.bindings[0].eligibility == KeyEligibility::ELIGIBLE,
        "opening annotation is ordinary canonical metadata");
  const KeyEvent prefix{InputKey::CHARACTER, U'k', {.control = true}};
  const KeyEvent suffix{InputKey::CHARACTER, U't', {.control = true}};
  check(take(f.managed->input(*f.app, prefix)), "opening sequence prefix admitted");
  take(f.app->tree().setEnabled(f.view.node(), false));
  allocationTest::remaining = 0;
  const auto query = f.managed->keyBindings();
  allocationTest::remaining = -1;
  check(!query && treeCause(query.error(), TreeError::NO_MEMORY), "retired projection OOM is typed failure");
  check(!take(f.managed->input(*f.app, suffix)) && !take(f.managed->input(*f.app, prefix)) && f.factories == 0,
        "scalar retirement rejects pending suffix and new prefix despite failed key removal");
  check(old.bindings.size() == 1 && old.bindings[0].label.bytes() == "Themes" &&
          old.bindings[0].eligibility == KeyEligibility::ELIGIBLE,
        "completed immutable metadata remains readable and historical");
  auto current = take(f.managed->keyBindings());
  check(current.bindings.empty(), "next successful projection follows existing retired-owner filtering");
}

ui::Scene *independentScene{};
bool independentPrepared{};

bool modelCause(const ManagedError &error, TreeError expected) {
  const auto *style = std::get_if<StyleError>(&error.cause);

  return treeCause(error, expected) || (style && style->cause == expected);
}

void defaultInitialAndDelegatedCommands() {
  std::size_t callbacks{};
  ui::ThemeSelectorOptions options;

  options.onCommitted = [&](std::string_view) -> std::expected<void, ManagedError> {
    ++callbacks;

    return {};
  };

  SelectorFixture f(options, "red");
  const auto initial = take(f.selector.snapshot());

  check(f.factories == 1 && callbacks == 0 && initial->status == ui::ThemeSelectionStatus::IDLE &&
          initial->lastCommittedId == "red" && !take(f.selector.lastApply()) && !f.open(),
        "startup choice commits after setup without a UI Apply callback, outcome or open");
  take(f.selector.preview("other"));
  take(f.selector.commit());
  check(take(f.selector.snapshot())->lastCommittedId == "other" && callbacks == 0 && !take(f.selector.lastApply()),
        "programmatic preview and commit use the same default model without UI Apply delivery");
  take(f.managed->onKey(ui::press("F2"), [reference = f.selector] {
    return reference.preview("red").and_then([reference] {
      return reference.commit();
    });
  }));
  check(take(f.managed->input(*f.app, KeyEvent{InputKey::F2})) &&
          take(f.selector.snapshot())->lastCommittedId == "red" && callbacks == 0,
        "application F2 handler uses the same default catalog and checked model commands");
  take(f.selector.open());

  const auto parent = take(f.app->tree().inspect(f.view.node())).parent;
  const auto oldChildren = take(f.app->tree().inspect(parent)).children;
  const auto before = f.factories;

  take(f.selector.open());
  check(f.factories == before && take(f.app->tree().inspect(parent)).children == oldChildren,
        "reopening refocuses the retained selector without creating another host or view");
  f.choose("Other");
  take(f.selector.apply());

  const auto completed = take(f.selector.lastApply());

  check(callbacks == 1 && completed && completed->committedId == "other", "UI Apply still owns its once-only delivery");
  take(f.scene.close());
  check(initial->catalog->choices.size() == 2 && initial->lastCommittedId == "red" &&
          take(f.selector.lastApply()) == completed && !f.selector.snapshot(),
        "owning catalog and Apply metadata survive shutdown without a live model/view reference");
}

void defaultInitialOrderingAndFactoryFailure() {
  ui::Ref<ThemeSelector> selector;
  ui::Ref<Button> subject;
  ManagedScene *managed{};
  Application *application{};
  bool configured{}, afterConfiguration{};
  std::size_t resolutions{}, factories{};
  ui::ThemeSelectorCatalog catalog;

  catalog.choices.emplace_back("red", i18n("red-label"), [&] {
    ++factories;
    afterConfiguration = configured;

    return theme();
  });
  catalog.selection.textResolver = [&](std::string_view) -> std::expected<std::string, TextResourceError> {
    ++resolutions;

    return "Red";
  };
  catalog.initialId = "red";

  StyleRule applicationRule, userRule;

  applicationRule.declarations.foreground = RgbColor{10, 10, 220};
  userRule.declarations.minWidth = 23;

  auto owner = ui::scene(ui::button(subject, "Subject"), ui::themeSelector(selector, catalog));

  owner.styleLayers({.maxLayers = 8});
  owner.styleLayer(StyleTier::APPLICATION, "application", StyleSheet{.rules = {applicationRule}});
  owner.styleLayer(StyleTier::USER, "user", StyleSheet{.rules = {userRule}});
  owner.configure([&](ManagedScene &scene, Application &app) {
    managed = &scene;
    application = &app;
    configured = true;
  });
  take(owner.prepareChecked());
  take(managed->prepare(*application, SELECTOR_VIEWPORT));

  ComputedStyle computed;

  take(application->tree().read(subject.node(), [&](const Button &button) {
    computed = button.computedStyle()->flatten();
  }));
  check(afterConfiguration && factories == 1 && resolutions == 1 && take(selector.snapshot())->lastCommittedId == "red",
        "one catalog normalization precedes view publication and initial factory follows all scene configurations");
  check(computed.normal.foreground == RgbColor{10, 10, 220} && computed.minWidth == 23,
        "default startup preserves configured APPLICATION and USER overrides");
  take(owner.close());

  for (const bool memory : {false, true}) {
    ui::Ref<ThemeSelector> failed;
    auto failure = ui::scene(ui::label("Body"),
                             ui::themeSelector(failed, ui::ThemeSelectorCatalog{.choices = {{"bad", "Bad",
                                                                                             [memory]() -> StyleSheet {
                                                                                               if (memory) {
                                                                                                 throw std::bad_alloc();
                                                                                               }

                                                                                               throw std::runtime_error(
                                                                                                 "initial factory");
                                                                                             }}},
                                                                                .initialId = "bad"}));
    const auto result = failure.prepareChecked();

    check(!result && modelCause(result.error(), memory ? TreeError::NO_MEMORY : TreeError::CALLBACK_FAILED) &&
            !failed.snapshot() && !take(failed.lastApply()),
          "initial factory failure is typed and never publishes the default selector or Apply outcome");
  }
}

void defaultCatalogRejectionAndMountRollback() {
  ui::Ref<ThemeSelector> invalid;
  ui::Ref<Dialog> unpublished;
  auto rejected = ui::scene(ui::label("Body"),
                            ui::themeSelector(invalid, ui::ThemeSelectorCatalog{.choices = {{"same", "First", theme},
                                                                                            {"same", "Second", theme}}})
                              .reference(unpublished));
  const auto result = rejected.prepareChecked();

  check(!result && modelCause(result.error(), TreeError::INVALID_ARGUMENT) && unpublished.node() == Node<Dialog>{} &&
          !invalid.snapshot(),
        "invalid catalog is rejected before creating or publishing its view");

  ui::Ref<ThemeSelector> first, second;
  auto duplicate = ui::scene(ui::label("Body"), ui::themeSelector(first, {{"first", "First", theme}}),
                             ui::themeSelector(second, {{"second", "Second", theme}}));
  const auto duplicated = duplicate.prepareChecked();

  check(!duplicated && modelCause(duplicated.error(), TreeError::INVALID_ARGUMENT) && !first.snapshot() &&
          !second.snapshot(),
        "two default installers fail without replacing or publishing either view");

  Fixture f;
  ui::Ref<ThemeSelector> failed;
  ui::Ref<Dialog> failedView;
  auto attempt =
    ui::overlayHost(ui::label("Body"), ui::themeSelector(failed, {{"red", "Red", theme}}).reference(failedView),
                    ui::dialog("Late failure", ui::label("Body"))
                      .setup([](ManagedScene &, Node<Dialog>) -> std::expected<void, ManagedError> {
                        return std::unexpected(ManagedError{ManagedPhase::MOUNT, {}, TreeError::CALLBACK_FAILED});
                      }));
  const auto mounted = ui::mount(*f.scene, std::move(attempt));

  check(!mounted && treeCause(mounted.error(), TreeError::CALLBACK_FAILED) && failedView.node() == Node<Dialog>{},
        "late low-level mount failure leaves the default view unpublished");

  ui::Ref<ThemeSelector> retry;

  take(ui::mount(*f.scene, ui::overlayHost(ui::label("Retry"), ui::themeSelector(retry, {{"red", "Red", theme}}))));
  take(f.scene->prepare(*f.app, SELECTOR_VIEWPORT));
  check(take(retry.snapshot())->catalog->choices.size() == 1,
        "attempt-owned model rollback permits a fresh default install in the same existing owner");

  ui::ThemeSelectionRef explicitModel;
  ui::Ref<ThemeSelector> conflict;
  int initialFactories{};
  auto explicitConflict =
    ui::scene(ui::label("Body"), ui::themeSelector(conflict, ui::ThemeSelectorCatalog{.choices = {{"default", "Default",
                                                                                                   [&] {
                                                                                                     ++initialFactories;
                                                                                                     return theme();
                                                                                                   }}},
                                                                                      .initialId = "default"}));

  explicitConflict | ui::themeSelection(explicitModel, {{"explicit", "Explicit", theme}});

  const auto conflicted = explicitConflict.prepareChecked();

  check(!conflicted && modelCause(conflicted.error(), TreeError::INVALID_ARGUMENT) && initialFactories == 0 &&
          !conflict.snapshot(),
        "pending explicit model conflicts before the initial theme factory is invoked");

  ui::ThemeSelectionRef original;
  auto originalOwner = ui::scene(ui::label("Original"));

  originalOwner | ui::themeSelection(original, {{"original", "Original", theme}});
  take(originalOwner.prepareChecked());

  const auto before = take(original.snapshot());
  ui::Ref<ThemeSelector> cannotReplace;
  const auto replacement = ui::mount(take(originalOwner.managed()).get(),
                                     ui::themeSelector(cannotReplace, {{"replacement", "Replacement", theme}}));

  check(!replacement && modelCause(replacement.error(), TreeError::INVALID_ARGUMENT) &&
          take(original.snapshot()) == before,
        "rejected default install never removes a previous explicit model");
  take(originalOwner.close());

  ui::Ref<ThemeSelector> legacyEmpty;
  auto legacy = ui::scene(ui::label("Body"), ui::themeSelector(legacyEmpty, {}));
  const auto empty = legacy.prepareChecked();

  check(!empty && empty.error().phase == ManagedPhase::INPUT && treeCause(empty.error(), TreeError::INVALID_ARGUMENT),
        "bare braces retain the legacy unpublished-model attachment failure");
}

void initialFactoryRemovalNeverPublishes() {
  ui::Ref<ThemeSelector> selector;
  ui::Ref<Dialog> view;
  ManagedScene *managed{};
  bool configured{}, rejectedReentry{}, removed{};
  auto token = std::make_shared<int>(1);
  std::weak_ptr<int> lifetime = token;
  auto owner =
    ui::scene(ui::label("Body"),
              ui::themeSelector(
                selector, ui::ThemeSelectorCatalog{.choices = {{"remove", "Remove",
                                                                [&, token] {
                                                                  const auto opened = selector.open();
                                                                  const auto previewed = selector.preview("remove");
                                                                  const auto committed = selector.commit();

                                                                  rejectedReentry =
                                                                    configured && !opened && !previewed && !committed &&
                                                                    treeCause(opened.error(), TreeError::CLOSED) &&
                                                                    treeCause(previewed.error(), TreeError::CLOSED) &&
                                                                    treeCause(committed.error(), TreeError::CLOSED) &&
                                                                    !selector.snapshot();
                                                                  take(managed->remove(view.node()));
                                                                  removed = true;

                                                                  return theme();
                                                                }}},
                                                   .initialId = "remove"})
                .reference(view));

  owner.configure([&](ManagedScene &scene) {
    managed = &scene;
    configured = true;
  });
  token.reset();

  const auto result = owner.prepareChecked();

  check(!result && modelCause(result.error(), TreeError::STALE_NODE) && rejectedReentry && removed &&
          !selector.snapshot() && !take(selector.lastApply()) && lifetime.expired(),
        "initial factory removal rejects stale attachment and releases default model/view captures");
}

void initialFactoryTargetsItsOwnNestedScene() {
  example::ReplayTerminal innerTerminal({}, 100, SELECTOR_VIEWPORT);
  example::ReplayTerminal outerTerminal({}, 100, SELECTOR_VIEWPORT);
  ui::SceneOptions innerOptions, outerOptions;
  ui::Ref<ThemeSelector> selector;

  innerOptions.clock = innerTerminal.clock();
  outerOptions.clock = outerTerminal.clock();

  auto inner = ui::scene(innerOptions, ui::label("Inner"),
                         ui::themeSelector(selector, ui::ThemeSelectorCatalog{.choices = {{"red", "Red",
                                                                                           [] {
                                                                                             ui::quit();

                                                                                             return theme();
                                                                                           }}},
                                                                              .initialId = "red"}));
  auto outer = ui::scene(ui::label("Outer"), outerOptions);

  outer.configure([&](ManagedScene &) {
    take(inner.prepareChecked());
  });
  take(outer.prepareChecked());
  take(inner.run(innerTerminal));
  take(outer.run(outerTerminal));
  std::cout << "nested initial factory inner-bytes=" << innerTerminal.output.size()
            << " outer-bytes=" << outerTerminal.output.size() << '\n';
  check(innerTerminal.output.empty() && !outerTerminal.output.empty(),
        "nested initial factory quit targets its own scene and restores the outer current scene");
}

void initialFactoryShortFailureStaysWithItsOwner() {
  ui::Ref<ThemeSelector> selector;
  ui::Ref<LineEdit> field;
  bool targetPublishedAtStop{};
  std::size_t innerNotifications{}, outerNotifications{}, reports{}, later{}, stopped{};
  std::optional<ManagedError> innerFailure;
  example::ReplayTerminal terminal({}, 100, SELECTOR_VIEWPORT);
  auto inner = ui::scene(
    ui::lineEdit(field, "Original"),
    ui::themeSelector(selector, ui::ThemeSelectorCatalog{.choices = {{"red", "Red",
                                                                      [field] {
                                                                        field.text().set(std::string_view("\xff", 1));

                                                                        return theme();
                                                                      }}},
                                                         .initialId = "red"}));

  inner.onError([&](const ManagedDiagnostic &) {
    ++innerNotifications;
  });
  inner.onStop([&]() -> std::expected<void, ManagedError> {
    ++stopped;
    targetPublishedAtStop = selector.snapshot().has_value();

    return std::unexpected(ManagedError{ManagedPhase::CLEANUP, {}, TreeError::NODE_LIMIT});
  });
  inner.reportOnError([&](const ui::SceneReport &report) {
    ++reports;
    check(report.failure && report.failure->setupStopped && report.failure->cleanup == TreeError::NODE_LIMIT,
          "inner final report retains the short primary and independent stop error");
  });

  auto outer = ui::scene(ui::label("Outer"));

  outer.onError([&](const ManagedDiagnostic &) {
    ++outerNotifications;
  });
  outer.configure([&](ManagedScene &) {
    const auto result = inner.prepareChecked();

    if (!result) {
      innerFailure = result.error();
    }
  });
  outer.configure([&](ManagedScene &) {
    ++later;
  });
  take(outer.prepareChecked());
  check(innerFailure && innerFailure->setupStopped && innerFailure->operation &&
          std::string_view(innerFailure->operation) == "text.set" && innerFailure->execution &&
          std::string_view(innerFailure->execution) == "scene.themeSelector" &&
          innerFailure->cleanup == TreeError::NODE_LIMIT && !targetPublishedAtStop,
        "initial short failure stops its own attachment before commit/publication without replacing the primary");
  check(innerNotifications == 1 && outerNotifications == 0 && later == 1 && stopped == 1 &&
          inner.runApp(terminal) == 1 && terminal.output.empty() && !terminal.closed && reports == 1,
        "nested setup attribution restores its parent and reports inner failure once without terminal entry");
  take(outer.close());
}

void defaultAdmissionAllocationFailures() {
  constexpr std::ptrdiff_t MAX_ADMISSION_BUDGET = 2048;

  for (const bool initial : {false, true}) {
    std::size_t failures{}, successes{};

    for (std::ptrdiff_t budget = 0; budget <= MAX_ADMISSION_BUDGET; ++budget) {
      ui::Ref<ThemeSelector> selector;
      ui::ThemeSelectorCatalog catalog;

      catalog.choices.emplace_back("red", "Red", theme);
      if (initial) {
        catalog.initialId = "red";
      }

      auto owner = ui::scene(ui::label("Body").setup([&](ManagedScene &, Node<Label>) {
        if (!initial) {
          allocationTest::remaining = budget;
        }

        return std::expected<void, ManagedError>{};
      }),
                             ui::themeSelector(selector, catalog));

      owner.configure([&](ManagedScene &) {
        if (initial) {
          allocationTest::remaining = budget;
        }
      });

      const auto result = owner.prepareChecked();

      allocationTest::remaining = -1;

      if (!result) {
        ++failures;
        check(modelCause(result.error(), TreeError::NO_MEMORY) && !selector.snapshot() && !take(selector.lastApply()),
              "default model or initial choice allocation failure is typed and never publishes its facade");
      } else {
        ++successes;
        check(take(selector.snapshot())->lastCommittedId ==
                (initial ? std::optional<std::string>("red") : std::nullopt),
              "successful admission preserves initial choice semantics");
        take(owner.close());
        std::cout << "default selector initial=" << initial << " OOM failures=" << failures
                  << " first-success-budget=" << budget << '\n';

        break;
      }
    }

    check(failures && successes,
          "default admission sweep reaches both allocation rejection and successful publication");
  }
}

void prepareIndependent() {
  independentPrepared = bool(independentScene->prepareChecked());
}

void finalSharedTargetAdmission() {
  ui::ThemeSelectorRef shared;
  ui::ThemeSelectionRef innerModel, outerModel;
  ManagedScene *innerManaged{};
  Application *innerApp{};
  auto inner = ui::scene(ui::overlayHost(ui::label("Inner"), ui::themeSelector(shared, innerModel)));
  inner | ui::themeSelection(innerModel, {{"inner", "Inner", theme}});
  inner.configure([&](ManagedScene &scene, Application &app) {
    innerManaged = &scene;
    innerApp = &app;
  });
  auto outer = ui::scene(ui::overlayHost(ui::label("Outer"), ui::themeSelector(shared, outerModel)));
  outer | ui::themeSelection(outerModel, {{"outer", "Outer", theme}});
  independentScene = &inner;
  outer.configure([](ManagedScene &) {
    // The next allocation is inside post-configuration attach, after the cold admission check.
    allocationTest::hookAfter = 0;
    allocationTest::hook = prepareIndependent;
  });
  const auto result = outer.prepareChecked();
  allocationTest::hook = nullptr;
  independentScene = nullptr;
  check(independentPrepared && !result && treeCause(result.error(), TreeError::INVALID_ARGUMENT),
        "final shared-target validation rejects independently published view");
  take(innerManaged->prepare(*innerApp, SELECTOR_VIEWPORT));
  take(innerApp->tree().frame([&] {
    const auto bounds = take(CellRect::from({0, 0}, SELECTOR_VIEWPORT));
    take(layoutTree(innerApp->tree(), take(innerApp->tree().root()), bounds, bounds));
  }));
  take(shared.open());
  take(innerModel.preview("inner"));
  take(shared.closeKeepingPreview());
  check(take(innerModel.snapshot())->previewedId == "inner" && bool(inner.checked()),
        "failed outer cleanup preserves inner target, model and commands");
}

void externalFactoryCannotApply() {
  std::size_t callbacks{};
  ui::ThemeSelectorOptions options;
  options.onCommitted = [&](std::string_view) -> std::expected<void, ManagedError> {
    ++callbacks;
    return {};
  };
  SelectorFixture f(options);
  take(f.selector.open());
  f.choose("Red 🙂é界");
  bool nestedSucceeded{};
  std::optional<ManagedError> nestedError;
  std::optional<std::source_location> nestedOrigin;
  std::size_t nestedAllocations{};
  f.otherFactory = [&] {
    nestedOrigin = std::source_location::current();
    const auto before = allocationTest::attempts;
    const auto nested = f.selector.apply(*nestedOrigin);
    nestedAllocations = allocationTest::attempts - before;
    nestedSucceeded = bool(nested);
    if (!nested) {
      nestedError = nested.error();
    }
  };
  const auto outer = f.selector.preview("other");
  const auto *style = nestedError ? std::get_if<StyleError>(&nestedError->cause) : nullptr;
  check(!nestedSucceeded && nestedError && nestedError->phase == ManagedPhase::STYLE && style &&
          style->cause == TreeError::WOULD_BLOCK && nestedError->operationOrigin && nestedOrigin &&
          nestedError->operationOrigin->line() == nestedOrigin->line(),
        "external preview factory Apply rejects exact model busy admission");
  check(outer && callbacks == 0 && !take(f.selector.lastApply()) && f.open() &&
          take(f.selector.snapshot())->status == ui::ThemeSelectionStatus::ACTIVE &&
          take(f.selector.snapshot())->previewedId == "other",
        "rejected nested Apply preserves outer preview, callback, outcome and open view");
  check(nestedAllocations == 0, "busy model admission precedes owning outcome allocation");
}

void ambientDialogDefaultsDoNotReinterpretSelector() {
  Fixture f;
  ui::Ref<ThemeSelector> selector;
  ui::Ref<Dialog> view;
  ui::ControlContext controls;
  int factories{};

  controls.defaults("Dialog", {.title = text("Hostile ambient title"),
                               .dialog = {.mode = DialogMode::NON_MODAL, .closeOnEscape = true}});
  controls.defaults("Label", {.width = 7});
  take(ui::mount(*f.scene,
                 ui::overlayHost(ui::button("Body",
                                            [] {
                                            }),
                                 ui::themeSelector(selector, ui::ThemeSelectorCatalog{.choices = {{"red", "Red",
                                                                                                   [&] {
                                                                                                     ++factories;

                                                                                                     return theme();
                                                                                                   }}}})
                                   .reference(view)),
                 controls));
  std::optional<DialogOptions> actual;
  const auto inspected = f.app->tree().read(view.node(), [&](const Dialog &dialog) {
    actual = dialog.options();
  });

  if (!inspected) {
    std::cerr << "selector Dialog read TreeError=" << static_cast<int>(inspected.error()) << '\n';
  }
  take(inspected);
  check(actual && actual->mode == DialogMode::MODAL && !actual->closeOnEscape,
        "native selector stays modal with eager Escape disabled despite hostile ambient Dialog defaults");
  // Use the same complete managed/layout/view convergence as ordinary selector fixtures.
  prepareSelector(*f.scene, *f.app, SELECTOR_VIEWPORT);
  check(factories == 0, "native selector still delays preview factories until preview");
  take(selector.open());
  check(take(f.app->tree().inspect(view.node())).visible, "native selector opens its real registered dialog");
  take(selector.cancel());
  check(!take(f.app->tree().inspect(view.node())).visible, "native selector cancellation remains bound");
}

Node<Widget> viewText(Application &app, Node<Widget> root, std::string_view caption) {
  Node<Widget> result;

  take(app.tree().read(root, [&](const Widget &widget) {
    if (const auto *button = dynamic_cast<const Button *>(&widget); button && button->text().bytes() == caption) {
      result = root;
    } else if (const auto *label = dynamic_cast<const Label *>(&widget); label && label->text().bytes() == caption) {
      result = root;
    }
  }));
  if (result != Node<Widget>{}) {
    return result;
  }
  for (const auto child : take(app.tree().inspect(root)).children) {
    result = viewText(app, child, caption);

    if (result != Node<Widget>{}) {
      return result;
    }
  }

  return {};
}

void sparseViewConstructionParity() {
  for (const bool external : {false, true}) {
    for (int path = 0; path != 5; ++path) {
      ui::ThemeSelectorRef selector;
      ui::ThemeSelectionRef model;
      ui::Ref<Dialog> view;
      ManagedScene *managed{};
      Application *app{};
      int previews{}, commits{}, factories{};
      const std::vector<ui::ThemeChoice> choices{{"red", "Red",
                                                  [&] {
                                                    ++previews;

                                                    return theme();
                                                  }},
                                                 {"other", "Other", [&] {
                                                    ++previews;

                                                    return theme();
                                                  }}};
      ui::ThemeSelectorOptions actual;

      actual.title = TextValue("Captured");
      actual.apply = TextValue("Captured apply");
      actual.cancel = TextValue("Captured cancel");
      actual.dialog.maximumPanelSize = {36, 16};
      actual.dialog.viewportMargin = 1;
      actual.openingShortcut.reset();
      actual.onCommitted = [&](std::string_view id) -> std::expected<void, ManagedError> {
        check(id == "red", "actual selector commits the chosen model ID");
        ++commits;

        return {};
      };
      const ui::ControlThemeSelectorSettings patch{
        .labels = {.apply = text("Use"),
                   .cancel = text("Back"),
                   .closeKeepingPreview = text("Keep"),
                   .emptyStatus = text("Pick"),
                   .errorStatus = text("Error"),
                   .conflictStatus = text("Conflict")},
        .textLimits = {.maxInputBytes = 128, .maxClusterBytes = 64, .maxGraphemes = 64, .maxCells = 96},
        .openingShortcut = {.value = "Ctrl+J"}};
      auto factory = [&] {
        ++factories;
        auto options = actual;

        if (path == 0) {
          options.title = TextValue("Styles");
          options.apply = TextValue("Use");
          options.cancel = TextValue("Back");
          options.closeKeepingPreview = TextValue("Keep");
          options.emptyStatus = TextValue("Pick");
          options.errorStatus = TextValue("Error");
          options.conflictStatus = TextValue("Conflict");
          options.textLimits = {128, 64, 64, 96};
          options.openingShortcut = "Ctrl+J";
        }
        auto recipe = external ? ui::themeSelector(selector, model, options)
                               : ui::themeSelector(selector, ui::ThemeSelectorCatalog{.choices = choices}, options);

        if (path == 1) {
          (void)std::move(recipe).title("Styles").themeSelectorSettings(patch);
        } else if (path == 2) {
          recipe = std::move(recipe) | ui::title("Styles") | ui::themeSelectorSettings(patch);
        } else if (path == 3) {
          auto sparse = patch;

          sparse.labels.cancel.reset();
          sparse.openingShortcut = {.enabled = true};
          (void)std::move(recipe).settings({.themeSelector = sparse}).variant("Picker");
        } else if (path == 4) {
          (void)std::move(recipe).themeSelectorSettings({.labels = {.apply = text("Factory loses")}});
        }

        return std::move(recipe).reference(view);
      };
      ui::ControlContext controls;

      controls.defaults("Dialog",
                        {.title = text("Ambient"), .dialog = {.mode = DialogMode::NON_MODAL, .closeOnEscape = true}});
      controls.defaults("Label", {.width = 9});
      controls.defaults("Button", {.width = 11});
      if (path == 3) {
        controls.defaults("ThemeSelector", {.themeSelector = {.labels = {.cancel = text("Back")}}});
        controls.define("Picker", "ThemeSelector", {.title = text("Styles")});
      }
      auto owner = [&]() -> ui::Scene {
        if (path == 4) {
          ui::SceneResourceOptions options;

          options.format = ui::SceneResourceFormat::CONFIGURATION;
          options.controls = controls;
          options.control<Dialog>(
            "View",
            [&](ui::SceneResourceArguments) {
              return factory();
            },
            ui::controlPropertySchema("ThemeSelector"));

          return ui::scene(
            R"(defaults{View{themeSelector{labels{cancel="Back" emptyStatus="Pick"} textLimits{maxInputBytes=128 maxClusterBytes=64 maxGraphemes=64 maxCells=96}}}}
            definitions{Picker=View{title="Styles" themeSelector{labels{apply="Use" closeKeepingPreview="Keep" errorStatus="Error" conflictStatus="Conflict"}}}}
            scene{OverlayHost{Button{"Body"} Picker{themeSelector={openingShortcut{value="Ctrl+J"}}}}})",
            options);
        }
        ui::SceneOptions options;

        options.controls = controls;

        if (path == 3) {
          return ui::scene(
            [&](ManagedScene &) {
              return ui::overlayHost(ui::button("Body"), factory());
            },
            options);
        }

        return ui::scene(options, ui::button("Body"), factory());
      }();
      owner | ui::style("Dialog.modal { bold:true; }");
      if (external) {
        owner | ui::themeSelection(model, {choices[0], choices[1]});
      }
      owner.configure([&](ManagedScene &scene, Application &application) {
        managed = &scene;
        app = &application;
      });
      if (path == 3) {
        check(factories == 0, "native selector SceneFactory stays lazy before semantic preflight");
      }
      take(owner.prepareChecked());
      prepareSelector(*managed, *app, SELECTOR_VIEWPORT);
      check(factories == 1 && previews == 0 && commits == 0, "view construction does not preview or commit");
      std::optional<DialogOptions> options;
      bool nativeStyle{};

      take(app->tree().read(view.node(), [&](const Dialog &dialog) {
        options = dialog.options();
        nativeStyle = dialog.computedStyle() && dialog.computedStyle()->normal.bold;
      }));
      check(options && options->mode == DialogMode::MODAL && !options->closeOnEscape &&
              options->maximumPanelSize == CellSize{36, 16} && options->viewportMargin == 1 && nativeStyle,
            "captured geometry and native Dialog/modal identity survive all selector schema paths");
      for (const auto caption : {"Styles", "Use", "Back", "Keep", "Pick", "Error", "Conflict"}) {
        const auto node = viewText(*app, view.node(), caption);

        check(node != Node<Widget>{}, "effective owning caption appears in the actual selector subtree");
      }
      const auto heading = viewText(*app, view.node(), "Styles");
      const auto apply = viewText(*app, view.node(), "Use");
      std::int32_t labelWidth{}, buttonWidth{};

      take(app->tree().read(heading, [&](const Widget &widget) {
        labelWidth = dynamic_cast<const Label &>(widget).sizePolicy().width.preferred;
      }));
      take(app->tree().read(apply, [&](const Widget &widget) {
        buttonWidth = dynamic_cast<const Button &>(widget).sizePolicy().width.preferred;
      }));
      check(labelWidth == 9 && buttonWidth == 11, "precharged source captions retain ordinary Label/Button defaults");
      if (path == 3) {
        check(take(managed->input(*app, KeyEvent{InputKey::CHARACTER, U'k', {.control = true}})),
              "enabled without captured shortcut restores the native sequence prefix");
        check(!take(app->tree().inspect(view.node())).visible, "opening sequence waits for its final stroke");
        check(take(managed->input(*app, KeyEvent{InputKey::CHARACTER, U't', {.control = true}})),
              "native default opening sequence completes");
      } else {
        check(take(managed->input(*app, KeyEvent{InputKey::CHARACTER, U'j', {.control = true}})),
              "value-only opening shortcut is routed");
      }
      check(take(app->tree().inspect(view.node())).visible && previews == 0, "opening invokes no theme factory");
      take(app->router().invoke(viewText(*app, view.node(), "Red"), {Action::ACTIVATE}));
      take(selector.apply());
      check(previews == 1 && commits == 1 && !take(app->tree().inspect(view.node())).visible,
            "actual choice preview and Apply preserve once-only callback and close");
      prepareSelector(*managed, *app, SELECTOR_VIEWPORT);
      take(selector.open());
      take(app->router().invoke(viewText(*app, view.node(), "Other"), {Action::ACTIVATE}));
      take(selector.cancel());
      check(previews == 2 && commits == 1 && take(selector.snapshot())->lastCommittedId == "red",
            "Cancel restores the committed native model without redelivery");
      prepareSelector(*managed, *app, SELECTOR_VIEWPORT);
      (void)take(app->tree().consumeFrameRequest());
      (void)take(app->scheduler().dispatch());
      take(managed->afterDispatch(*app));
      check(take(app->tree().consumeFrameRequest()) == Invalidation::NONE,
            "settled closed selector has no idle redraw");
      take(owner.close());
      check(!selector.open() && !view.geometry(), "source view and service retire through existing cleanup");
    }
  }
}

void sparseResolverAndDisabledShortcut() {
  for (const bool ownResolver : {false, true}) {
    ui::ThemeSelectorRef selector;
    ui::Ref<Dialog> view;
    int resourceCalls{}, ownCalls{}, previews{}, commits{};
    bool repaired{};
    auto resourceToken = std::make_shared<int>(1);
    std::weak_ptr<int> borrowed = resourceToken;
    {
      ui::ThemeSelectorOptions actual;
      ui::SceneResourceOptions options;

      actual.openingShortcut = "Ctrl+Q";
      actual.onCommitted = [&](std::string_view) -> std::expected<void, ManagedError> {
        ++commits;

        return {};
      };
      if (ownResolver) {
        actual.textResolver = [&](std::string_view) -> std::expected<std::string, TextResourceError> {
          ++ownCalls;

          return "Use";
        };
      }
      options.format = ui::SceneResourceFormat::CONFIGURATION;
      options.resolver = [resourceToken, &resourceCalls,
                          &repaired](std::string_view) -> std::expected<std::string, TextResourceError> {
        ++resourceCalls;
        if (!repaired) {
          return std::unexpected(TextResourceError::MISSING_RESOURCE);
        }

        return "Use";
      };
      options.control<Widget>(
        "View",
        [&](ui::SceneResourceArguments) {
          return ui::detail::Access::erase(ui::themeSelector(selector,
                                                             ui::ThemeSelectorCatalog{.choices = {{"red", "Red",
                                                                                                   [&] {
                                                                                                     ++previews;

                                                                                                     return theme();
                                                                                                   }}}},
                                                             actual)
                                             .reference(view));
        },
        ui::controlPropertySchema("ThemeSelector"));
      const auto source =
        R"(scene{OverlayHost{Button{"Body"} View{themeSelector{labels{apply=i18n("apply")} openingShortcut{enabled=false value="Ctrl+J"}}}}})";

      resourceToken.reset();
      if (!ownResolver) {
        auto failed = ui::scene(source, options);
        const auto result = failed.prepareChecked();

        check(!result && result.error().resource == TextResourceError::MISSING_RESOURCE &&
                view.node() == Node<Dialog>{},
              "constructor-only resource error retains its category and publishes no view");
        take(failed.close());
        repaired = true;
      }
      ManagedScene *managed{};
      Application *app{};
      auto owner = ui::scene(source, options);

      owner.configure([&](ManagedScene &scene, Application &application) {
        managed = &scene;
        app = &application;
      });
      take(owner.prepareChecked());
      prepareSelector(*managed, *app, SELECTOR_VIEWPORT);
      check(take(managed->keyBindings()).bindings.empty(), "enabled=false clears captured and explicit valid shortcut");
      check(ownCalls == (ownResolver ? 1 : 0) && resourceCalls == (ownResolver ? 0 : 2),
            "explicit native resolver wins; resource fallback is used only for active constructor expressions");
      take(selector.open());
      take(app->router().invoke(viewText(*app, view.node(), "Red"), {Action::ACTIVATE}));
      take(selector.apply());
      check(previews == 1 && commits == 1 && ownCalls == (ownResolver ? 1 : 0) &&
              resourceCalls == (ownResolver ? 0 : 2),
            "future preview and committed callbacks retain no constructor resolver work");
      take(owner.close());
    }
    check(borrowed.expired(), "prepare-only resolver captures retire without a runtime record borrow");
  }
}

void sparseCatalogConstructionParity() {
  for (int path = 0; path != 5; ++path) {
    ui::ThemeSelectorRef selector;
    ui::Ref<Dialog> view;
    ManagedScene *managed{};
    Application *app{};
    int previews{}, commits{}, resolutions{}, constructions{};
    ui::ThemeSelectorCatalog catalog;
    catalog.choices = {{"red", i18n("red"),
                        [&] {
                          ++previews;
                          return theme();
                        },
                        text("Description")},
                       {"sky", "Sky", [&] {
                          ++previews;
                          return theme();
                        }}};
    catalog.selection.maxChoices = 1;
    catalog.selection.textResolver = [&](std::string_view) -> std::expected<std::string, TextResourceError> {
      ++resolutions;
      return "Red界";
    };
    catalog.initialId = "sky";
    const ui::ControlThemeCatalogSettings patch{
      .maxChoices = 2,
      .maxIdBytes = 3,
      .maxLabelBytes = 16,
      .maxDescriptionBytes = 32,
      .maxTextBytes = 128,
      .textLimits = {.maxInputBytes = 64, .maxClusterBytes = 64, .maxGraphemes = 32, .maxCells = 64},
      .initialId = {.value = "red"},
      .layers = {.enabled = true, .maxLayers = 4, .maxRules = 8, .maxDeclarations = 16, .maxOwnedBytes = 4096}};
    ui::ThemeSelectorOptions actual;
    actual.onCommitted = [&](std::string_view) -> std::expected<void, ManagedError> {
      ++commits;
      return {};
    };
    auto factory = [&] {
      ++constructions;
      auto captured = catalog;
      if (path == 0) {
        captured.selection.maxChoices = 2;
        captured.selection.maxIdBytes = 3;
        captured.selection.maxLabelBytes = 16;
        captured.selection.maxDescriptionBytes = 32;
        captured.selection.maxTextBytes = 128;
        captured.selection.textLimits = {64, 64, 32, 64};
        captured.selection.layers = StyleLayerOptions{4, 8, 16, 4096};
        captured.initialId = "red";
      }
      auto recipe = ui::themeSelector(selector, captured, actual).reference(view);
      if (path == 1) {
        (void)std::move(recipe).themeCatalogSettings(patch);
      }
      if (path == 2) {
        recipe = std::move(recipe) | ui::themeCatalogSettings(patch);
      }
      if (path == 4) {
        (void)std::move(recipe).variant("Picker");
      }
      return recipe;
    };
    auto owner = [&]() -> ui::Scene {
      if (path == 3) {
        ui::SceneResourceOptions options;
        options.format = ui::SceneResourceFormat::CONFIGURATION;
        options.control<Dialog>(
          "Catalog",
          [&](ui::SceneResourceArguments) {
            return factory();
          },
          ui::controlPropertySchema("ThemeSelectorCatalog"));
        return ui::scene(
          R"(defaults{Catalog{themeCatalog{maxChoices=2 maxIdBytes=3 maxLabelBytes=16 maxDescriptionBytes=32 maxTextBytes=128 textLimits{maxInputBytes=64 maxClusterBytes=64 maxGraphemes=32 maxCells=64}}}}
          definitions{Picker=Catalog{themeCatalog{initialId{value="red"}}}}
          scene{OverlayHost{Button{"Body"} Picker{themeCatalog={layers{enabled=true maxLayers=4 maxRules=8 maxDeclarations=16 maxOwnedBytes=4096}}}}})",
          options);
      }
      ui::SceneOptions options;
      if (path == 4) {
        options.controls.defaults("ThemeSelectorCatalog", {.themeCatalog = patch});
        options.controls.define("Picker", "ThemeSelector");
        return ui::scene(
          [&](ManagedScene &) {
            return ui::overlayHost(ui::button("Body"), factory());
          },
          options);
      }
      return ui::scene(ui::button("Body"), factory());
    }();
    owner.styleLayers({4, 8, 16, 4096});
    owner | ui::style("Dialog.modal { bold:true; }");
    owner.configure([&](ManagedScene &scene, Application &application) {
      managed = &scene;
      app = &application;
    });
    if (path == 3 || path == 4) {
      check(constructions == 0, "catalog recipe factory stays cold before prepare");
    }
    const auto prepared = owner.prepareChecked();
    if (!prepared) {
      std::cerr << "catalog construction path=" << path << '\n';
      ui::reportToStderr({.failure = prepared.error()});
    }
    take(prepared);
    prepareSelector(*managed, *app, SELECTOR_VIEWPORT);
    const auto snapshot = take(selector.snapshot());
    check(snapshot->catalog->choices.size() == 2 && snapshot->catalog->choices.front()->label.bytes() == "Red界" &&
            snapshot->lastCommittedId == "red" && previews == 1 && commits == 0 && resolutions == 1 &&
            constructions == 1,
          "native/method/pipe/resource catalog normalizes once and performs one startup preview without onCommitted");
    bool nativeStyle{};
    take(app->tree().read(view.node(), [&](const Dialog &dialog) {
      nativeStyle = dialog.options().mode == DialogMode::MODAL && !dialog.options().closeOnEscape &&
                    dialog.computedStyle() && dialog.computedStyle()->normal.bold;
    }));
    check(nativeStyle, "catalog semantic ancestry preserves native Dialog/modal visual identity");
    take(selector.open());
    take(selector.cancel());
    take(owner.close());
    check(!selector.snapshot() && !view.geometry(), "catalog and managed references retire together");
  }
}

void sparseCatalogAdmissionAndClearing() {
  for (int scenario = 0; scenario != 8; ++scenario) {
    ui::ThemeSelectorRef selector;
    ui::Ref<Dialog> view;
    ui::ThemeSelectorCatalog catalog;
    int previews{};
    catalog.choices = {{"red", "Red",
                        [&] {
                          ++previews;
                          return theme();
                        }},
                       {"sky", "Sky", theme}};
    catalog.initialId = "red";
    ui::ControlThemeCatalogSettings patch;
    if (scenario == 0) {
      patch.initialId.enabled = false;
    }
    if (scenario == 1) {
      patch.initialId.enabled = true;
    }
    if (scenario == 2) {
      patch.initialId.value = "missing";
    }
    if (scenario == 3) {
      catalog.initialId.reset();
      patch.initialId.enabled = true;
    }
    if (scenario == 4) {
      patch.maxChoices = 1;
    }
    if (scenario == 5) {
      patch.maxIdBytes = 2;
    }
    if (scenario == 6) {
      patch.textLimits.maxCells = 1;
    }
    if (scenario == 7) {
      patch.layers = {.enabled = true, .maxLayers = 4};
    }
    auto owner =
      ui::scene(ui::button("Body"), ui::themeSelector(selector, catalog).themeCatalogSettings(patch).reference(view));
    if (scenario == 7) {
      owner.styleLayers({.maxLayers = 8});
    }
    const auto result = owner.prepareChecked();
    if (scenario < 2) {
      take(result);
      check(take(selector.snapshot())->lastCommittedId ==
                (scenario == 0 ? std::optional<std::string>{} : std::optional<std::string>{"red"}) &&
              previews == (scenario == 0 ? 0 : 1),
            "false clears and true retains the captured initial ID");
    } else {
      check(!result, "invalid effective catalog inputs fail preparation");
      check(modelCause(result.error(), TreeError::INVALID_ARGUMENT),
            "catalog rejection retains typed INVALID_ARGUMENT");
      check(!selector.snapshot(), "failed catalog preparation retires its model");
      // Startup admission can fail after publication; an observing Ref keeps its stale identity.
      check(!view.geometry(), "failed catalog preparation exposes no usable view");
      check(previews == (scenario == 7 ? 1 : 0), "only established-layer rejection follows the native preview factory");
    }
    take(owner.close());
  }
  ui::ThemeSelectionRef model;
  ui::ThemeSelectorRef selector;
  const ui::ThemeChoice choices[]{{"red", "Red", theme}};
  auto owner =
    ui::scene(ui::button("Body"), ui::themeSelector(selector, model).themeCatalogSettings({.maxChoices = 2}));
  owner | ui::themeSelection(model, {choices[0]});
  const auto result = owner.prepareChecked();
  check(!result && result.error().sceneResource &&
          result.error().sceneResource->code == SceneResourceErrorCode::UNKNOWN_PROPERTY && !selector.snapshot(),
        "external-model view cannot acquire catalog capability from a grouped patch");
  take(owner.close());
}

} // namespace

namespace {
bool selectorContains(WidgetTree &tree, Node<Widget> root, Node<Widget> node) {
  while (node != Node<Widget>{}) {
    if (node == root) {
      return true;
    }
    node = take(tree.inspect(node)).parent;
  }
  return false;
}

Node<Widget> selectorLabel(SelectorFixture &f, Node<Widget> root, std::string_view caption) {
  bool matches{};
  take(f.app->tree().read(root, [&](const Widget &widget) {
    const auto *label = dynamic_cast<const Label *>(&widget);
    matches = label && label->text().bytes() == caption;
  }));
  if (matches) {
    return root;
  }
  for (const auto child : take(f.app->tree().inspect(root)).children) {
    auto found = selectorLabel(f, child, caption);
    if (found != Node<Widget>{}) {
      return found;
    }
  }
  return {};
}

struct SelectorLayoutConsumer final : ui::detail::SceneActivity {
  Node<Widget> sibling;
  bool running{true};
  std::size_t calls{};
  std::uint64_t forbiddenRevision{};
  bool stale{};
  bool valid{};

  bool active() const noexcept override {
    return running;
  }

  void service() noexcept override {
  }

  void cancel() noexcept override {
    running = false;
  }

  void layoutPrepared(const LayoutSnapshot &snapshot) noexcept override {
    ++calls;
    const auto revision = snapshot.geometryRevision();
    const auto geometry = snapshot.geometry(sibling);
    stale = stale || (revision && *revision == forbiddenRevision);
    valid = geometry && geometry->geometry.valid;
  }
};

LayoutSnapshot captureSelectorLayout(ManagedScene &managed, Application &app, CellSize size = SELECTOR_VIEWPORT) {
  std::optional<LayoutSnapshot> layout;

  take(app.tree().frame([&] {
    const auto bounds = take(CellRect::from({0, 0}, size));
    take(layoutTree(app.tree(), take(app.tree().root()), bounds, bounds));
    layout = take(LayoutSnapshot::capture(app.tree(), managed.root(), LayoutSnapshotProfile::GEOMETRY));
  }));
  take(app.tree().consumeFrameRequest());

  return std::move(*layout);
}

void queueSelectorShortcut(SelectorFixture &f) {
  take(f.managed->input(*f.app, KeyEvent{InputKey::CHARACTER, U'k', {.control = true}}));
  take(f.managed->input(*f.app, KeyEvent{InputKey::CHARACTER, U't', {.control = true}}));
}

struct BlurSelectorFixture {
  ui::Ref<ThemeSelector> selector;
  ui::Ref<Dialog> view;
  ui::Ref<LineEdit> editor;
  ui::Ref<Label> status;
  ui::Ref<Button> opener;
  ManagedScene *managed{};
  Application *app{};
  bool deferred;
  std::size_t blurs{};
  std::size_t factories{};
  std::optional<std::expected<void, ManagedError>> opened;
  ui::Scene scene;

  explicit BlurSelectorFixture(bool deferred)
      : deferred(deferred),
        scene(ui::scene(
          ui::vbox(ui::lineEdit(editor, "old", ui::LineEditConfig{.options = {.editMode = EditMode::ON_COMPLETION}}),
                   ui::label(status, "Ready"),
                   ui::button(opener, "Themes",
                              [this] {
                                opened.emplace(this->deferred ? selector.requestOpen() : selector.open());
                              })),
          ui::themeSelector(selector, {{"red", "Red",
                                        [this] {
                                          ++factories;
                                          return theme();
                                        }}})
            .reference(view))) {
    scene.configure([this](ManagedScene &owner, Application &application) {
      managed = &owner;
      app = &application;
    });
    take(scene.prepareChecked());
    take(managed->onEditingFinished(editor.node(), [this](const EditingFinishedEvent &event) {
      if (event.reason == EditingFinishedReason::FOCUS_LOST) {
        ++blurs;
        take((status.text() = "After blur").result());
      }
    }));
    prepareSelector(*managed, *app, SELECTOR_VIEWPORT);
    take(managed->focus(editor.node()));
    prepareSelector(*managed, *app, SELECTOR_VIEWPORT);
  }

  void pressThemes() {
    const auto geometry = take(app->tree().inspect(opener.node())).geometry;
    const auto point = geometry.surface.intersection(geometry.clip).origin();
    take(app->router().dispatch(MouseInputEvent{point.x, point.y, MouseButton::LEFT, MouseAction::PRESS}));
  }
};

void ordinaryBlurOpenAndRequest() {
  for (const bool deferred : {false, true}) {
    for (const bool dirty : {false, true}) {
      BlurSelectorFixture f(deferred);

      if (dirty) {
        take(f.app->router().dispatch(PasteInputEvent{"new"}));
        prepareSelector(*f.managed, *f.app, SELECTOR_VIEWPORT);
      }

      f.pressThemes();
      check(f.blurs == 1 && f.opened && !take(f.view.opened()) && f.factories == 0,
            "same mouse PRESS blurs ordinary LineEdit and changes Label before Themes activation");

      if (!deferred) {
        check(!*f.opened && treeCause(f.opened->error(), TreeError::INVALID_GEOMETRY),
              "unchanged synchronous open reproduces INVALID_GEOMETRY on the real blur-to-button path");
        std::cerr << "PRTLS-398 ordinary LineEdit old open: INVALID_GEOMETRY; dirty=" << dirty << '\n';
      } else {
        check(bool(*f.opened) && take(f.app->router().focused()) == f.opener.node(),
              "requestOpen admits without modal, focus, model or factory publication");
        prepareSelector(*f.managed, *f.app, SELECTOR_VIEWPORT);
        check(take(f.view.opened()) &&
                selectorContains(f.app->tree(), f.view.node(), take(f.app->router().focused())) && f.factories == 0,
              "fresh layout completes exactly one deferred modal opening without a theme factory");
      }
    }
  }
}

void requestImmediateTinyAndCoalescedFailure() {
  ui::ThemeSelectorRef cold;
  check(treeCause(cold.requestOpen().error(), TreeError::CLOSED), "cold requestOpen retains checked admission");
  SelectorFixture immediate;
  std::optional<ManagedError> foreign;
  std::thread worker([&] {
    const auto result = immediate.selector.requestOpen();
    if (!result) {
      foreign = result.error();
    }
  });
  worker.join();
  check(foreign && treeCause(*foreign, TreeError::WRONG_THREAD) && !immediate.open(),
        "foreign requestOpen does not inspect mutable state or queue a request");
  take(immediate.selector.requestOpen());
  check(immediate.open(), "fresh requestOpen preserves immediate checked opening");

  SelectorFixture tiny;
  tiny.prepare({3, 3});
  const auto rejected = tiny.selector.requestOpen();
  check(!rejected && treeCause(rejected.error(), TreeError::INVALID_GEOMETRY) && !tiny.open(),
        "fresh tiny geometry is synchronous rejection rather than queued success");
  tiny.prepare();
  check(!tiny.open(), "fresh tiny rejection did not leave an opening request");

  SelectorFixture f;
  std::size_t reports{};
  std::optional<ManagedError> failure;
  take(f.managed->onError([&](const ManagedDiagnostic &diagnostic) {
    ++reports;
    failure = diagnostic.error;
  }));
  take(f.app->tree().invalidate(f.opener.node(), Invalidation::LAYOUT));
  const auto firstOrigin = std::source_location::current();
  take(f.selector.requestOpen(firstOrigin));
  check(take(f.app->tree().consumeFrameRequest()) == Invalidation::LAYOUT, "admission requests a fresh layout");
  take(f.selector.requestOpen());
  check(take(f.app->tree().consumeFrameRequest()) == Invalidation::NONE,
        "repeated pending requests coalesce without another invalidation");
  auto layout = captureSelectorLayout(*f.managed, *f.app, {3, 3});
  const auto prepared = f.managed->prepareViews(*f.app, layout);
  check(!prepared && prepared.error() == TreeError::INVALID_GEOMETRY && reports == 1 && failure &&
          treeCause(*failure, TreeError::INVALID_GEOMETRY) && failure->operation &&
          std::string_view(failure->operation) == "ThemeSelector" && failure->operationOrigin &&
          failure->operationOrigin->line() == firstOrigin.line() && !f.open() && !f.factories,
        "deferred public tiny failure retains its first origin and reaches the preparation boundary once");
  layout = captureSelectorLayout(*f.managed, *f.app);
  take(f.managed->prepareViews(*f.app, layout));
  check(reports == 1 && !f.open(), "failed deferred attempt is consumed and cannot silently retry");
}

void pendingCancellationAndSynchronousOpen() {
  for (int action = 0; action != 3; ++action) {
    SelectorFixture f;
    take(f.selector.preview("red"));
    take(f.app->tree().invalidate(f.opener.node(), Invalidation::LAYOUT));
    take(f.selector.requestOpen());

    if (action == 0) {
      take(f.selector.closeKeepingPreview());
    }
    if (action == 1) {
      take(f.selector.cancel());
    }
    if (action == 2) {
      take(f.view.dismiss().result());
    }

    f.prepare();
    check(!f.open() && take(f.selector.snapshot())->status ==
                         (action == 1 ? ui::ThemeSelectionStatus::IDLE : ui::ThemeSelectionStatus::ACTIVE),
          "selector keep/cancel and direct Dialog dismissal revoke a closed pending view");
    check(!f.selector.closeKeepingPreview(), "closed no-pending selector retains its previous rejection");
    take(f.app->tree().invalidate(f.opener.node(), Invalidation::LAYOUT));
    take(f.selector.requestOpen());
    f.prepare();
    check(f.open(), "cancelled pending request can be replaced by a fresh admission");
  }

  for (const bool tiny : {false, true}) {
    SelectorFixture f;
    take(f.app->tree().invalidate(f.opener.node(), Invalidation::LAYOUT));
    take(f.selector.requestOpen());
    const auto stale = f.selector.open();
    check(!stale && treeCause(stale.error(), TreeError::INVALID_GEOMETRY),
          "synchronous invalid-geometry failure preserves the independently admitted request");
    auto layout = captureSelectorLayout(*f.managed, *f.app, tiny ? CellSize{3, 3} : SELECTOR_VIEWPORT);
    const auto opened = f.selector.open();
    check(tiny ? (!opened && treeCause(opened.error(), TreeError::INVALID_GEOMETRY)) : bool(opened),
          "fresh synchronous open keeps its exact minimum-size semantics");
    if (!tiny) {
      take(f.view.dismiss().result());
    }
    layout = captureSelectorLayout(*f.managed, *f.app);
    take(f.managed->prepareViews(*f.app, layout));
    check(!f.open(), "fresh synchronous open consumes the obsolete pending request before its attempt");
  }

  SelectorFixture restoration;
  take(restoration.selector.preview("red"));
  take(restoration.app->tree().invalidate(restoration.opener.node(), Invalidation::LAYOUT));
  take(restoration.selector.requestOpen());
  take(restoration.managed->theme(theme()));
  const auto cancelled = restoration.selector.cancel();
  check(!cancelled && modelCause(cancelled.error(), TreeError::INVALID_ARGUMENT),
        "pending cancellation preserves the exact failed restoration result after a foreign theme handoff");
  restoration.prepare();
  check(!restoration.open(), "failed restoration cannot resurrect the already cancelled pending opening");

  for (const bool host : {false, true}) {
    SelectorFixture f;
    take(f.app->tree().invalidate(f.opener.node(), Invalidation::LAYOUT));
    take(f.selector.requestOpen());
    const auto removed = host ? take(f.app->tree().inspect(f.view.node())).parent : Node<Widget>(f.view.node());
    take(f.app->tree().remove(removed));
    f.prepare();
    check(!f.selector.snapshot() && f.factories == 0, "view or host removal revokes admission without resurrection");
  }

  SelectorFixture closed;
  take(closed.app->tree().invalidate(closed.opener.node(), Invalidation::LAYOUT));
  take(closed.selector.requestOpen());
  take(closed.scene.close());
  check(!closed.selector.requestOpen() && !take(closed.selector.lastApply()),
        "scene retirement drops the pending request without fabricating Apply metadata");
}

void pendingCompletionUsesCurrentModelAndFocusGuard() {
  SelectorFixture f;
  take(f.app->tree().invalidate(f.opener.node(), Invalidation::LAYOUT));
  take(f.selector.requestOpen());
  take(f.selector.preview("other"));
  f.prepare();
  const auto apply = f.button(f.view.node(), "Apply");
  const auto status = selectorLabel(f, f.view.node(), "Choose a theme to preview");
  check(take(f.app->tree().inspect(apply)).enabled && status != Node<Widget>{} &&
          take(f.app->tree().inspect(status)).visible,
        "deferred completion refreshes actual Apply and current status before the first painted view");
  take(f.selector.apply());
  check(take(f.selector.lastApply())->committedId == "other",
        "completion derives its selected row from the current model, rather than an admission snapshot");

  SelectorFixture superseded;
  take(superseded.selector.preview("red"));
  take(superseded.app->tree().invalidate(superseded.opener.node(), Invalidation::LAYOUT));
  take(superseded.selector.requestOpen());
  take(superseded.managed->theme(theme()));
  superseded.prepare();
  const auto conflict = selectorLabel(superseded, superseded.view.node(),
                                      "Theme changed elsewhere; preview again or close keeping preview");
  check(conflict != Node<Widget>{} && take(superseded.app->tree().inspect(conflict)).visible &&
          !take(superseded.app->tree().inspect(superseded.button(superseded.view.node(), "Apply"))).enabled,
        "deferred presentation reflects current supersession rather than the closed view's old status");

  for (const bool remove : {false, true}) {
    BlurSelectorFixture owner(true);
    bool blocked{};
    take(owner.managed->onEditingFinished(owner.editor.node(), [&](const EditingFinishedEvent &event) {
      if (event.reason == EditingFinishedReason::FOCUS_LOST) {
        const auto reentered = owner.selector.requestOpen();
        blocked = !reentered && treeCause(reentered.error(), TreeError::WOULD_BLOCK);
        if (remove) {
          take(owner.app->tree().remove(owner.view.node()));
        }
      }
    }));
    take(owner.app->tree().invalidate(owner.opener.node(), Invalidation::LAYOUT));
    take(owner.selector.requestOpen());
    auto consumer = std::make_shared<SelectorLayoutConsumer>();
    consumer->sibling = owner.status.node();
    take(ui::detail::SceneAccess::admitActivity(*owner.managed, consumer));
    auto layout = captureSelectorLayout(*owner.managed, *owner.app);
    consumer->forbiddenRevision = take(layout.geometryRevision());
    take(owner.managed->prepareViews(*owner.app, layout));
    check(consumer->calls == 0, "opening pass never delivers its pre-open snapshot to a sibling layout consumer");
    check(blocked, "deferred focus notification cannot reenter the selector transition");
    if (remove) {
      prepareSelector(*owner.managed, *owner.app, SELECTOR_VIEWPORT);
      check(!owner.selector.snapshot(), "focus callback can retire the selector without a stale completion access");
    } else {
      check(take(owner.app->tree().consumeFrameRequest()) == Invalidation::LAYOUT &&
              !take(owner.app->tree().inspect(owner.status.node())).geometry.valid,
            "consumed opening pass leaves its invalidated sibling geometry for a fresh layout");
      prepareSelector(*owner.managed, *owner.app, SELECTOR_VIEWPORT);
      check(take(owner.app->tree().inspect(owner.status.node())).geometry.valid && consumer->calls != 0 &&
              !consumer->stale && consumer->valid,
            "subsequent preparation converges and delivers only fresh sibling geometry");
    }
  }
}

void pendingShortcutKeepsReportOnlyPolicy() {
  for (int order = 0; order != 3; ++order) {
    SelectorFixture f;
    std::size_t reports{};
    std::optional<ManagedError> failure;
    take(f.managed->onError([&](const ManagedDiagnostic &diagnostic) {
      ++reports;
      failure = diagnostic.error;
    }));
    take(f.app->tree().invalidate(f.opener.node(), Invalidation::LAYOUT));
    const auto publicOrigin = std::source_location::current();

    if (order == 1) {
      take(f.selector.requestOpen(publicOrigin));
    }
    queueSelectorShortcut(f);
    if (order == 2) {
      take(f.selector.requestOpen(publicOrigin));
    }

    check(!f.open() && reports == 0, "shortcut admission publishes no early modal or diagnostic");
    auto layout = captureSelectorLayout(*f.managed, *f.app, {3, 3});
    const auto prepared = f.managed->prepareViews(*f.app, layout);
    check(bool(prepared) == (order != 1) && reports == 1 && failure &&
            treeCause(*failure, TreeError::INVALID_GEOMETRY) && bool(f.scene.checked()),
          "coalescing preserves first public/runtime or shortcut/report-only delivery policy");
    check(failure->operationOrigin &&
            (order == 1 ? failure->operationOrigin->line() == publicOrigin.line()
                        : std::string_view(failure->operationOrigin->file_name()).ends_with("theme_selector.cpp")),
          "coalescing preserves the first request origin with its delivery policy");
    layout = captureSelectorLayout(*f.managed, *f.app);
    take(f.managed->prepareViews(*f.app, layout));
    check(reports == 1 && !f.open(), "report-only completion never duplicates its diagnostic on another pass");
    if (order != 1) {
      take(f.selector.requestOpen());
      check(f.open(), "recoverable deferred shortcut failure permits later normal opening");
    }

    example::ReplayTerminal terminal{{}, 5000, SELECTOR_VIEWPORT};
    const auto completed = f.scene.run(terminal);
    check(bool(completed) == (order != 1) && reports == 1,
          "actual runner preserves report-only success versus public primary failure without duplicate delivery");
    if (order == 1) {
      check(treeCause(completed.error(), TreeError::INVALID_GEOMETRY) && completed.error().operationOrigin &&
              completed.error().operationOrigin->line() == publicOrigin.line(),
            "public pending failure remains the exact original primary result at the runtime boundary");
    }
  }

  for (const bool removeHost : {false, true}) {
    SelectorFixture f;
    std::size_t reports{};
    bool blocked{}, closeBlocked{};
    take(f.managed->onError([&](const ManagedDiagnostic &) {
      ++reports;
      const auto reentered = f.selector.requestOpen();
      blocked = !reentered && treeCause(reentered.error(), TreeError::WOULD_BLOCK);
      const auto closed = f.managed->close();
      closeBlocked = !closed && treeCause(closed.error(), TreeError::WOULD_BLOCK);
      const auto removed = removeHost ? take(f.app->tree().inspect(f.view.node())).parent : Node<Widget>(f.view.node());
      take(f.app->tree().remove(removed));
    }));
    take(f.app->tree().invalidate(f.opener.node(), Invalidation::LAYOUT));
    queueSelectorShortcut(f);
    const auto layout = captureSelectorLayout(*f.managed, *f.app, {3, 3});
    take(f.managed->prepareViews(*f.app, layout));
    check(reports == 1 && blocked && closeBlocked && bool(f.scene.checked()),
          "report-only observer reentry/close guards survive selector or host removal");
    f.prepare();
    check(reports == 1 && !f.selector.snapshot(), "observer retirement cannot reopen or report abandoned work again");

    example::ReplayTerminal terminal{{}, 5000, SELECTOR_VIEWPORT};
    take(f.scene.run(terminal));
    check(reports == 1, "observer removal leaves the actual runner healthy without duplicate reporting");
  }

  SelectorFixture nested;
  std::size_t reports{};
  take(nested.managed->onError([&](const ManagedDiagnostic &) {
    ++reports;
    take(nested.managed->reportError({ManagedPhase::INPUT, {}, TreeError::DEPTH_LIMIT, {}, {}}));
    throw std::runtime_error("observer failed");
  }));
  take(nested.app->tree().invalidate(nested.opener.node(), Invalidation::LAYOUT));
  queueSelectorShortcut(nested);
  const auto layout = captureSelectorLayout(*nested.managed, *nested.app, {3, 3});
  take(nested.managed->prepareViews(*nested.app, layout));
  const auto diagnostics = take(nested.managed->diagnostics());
  check(reports == 1 && bool(nested.scene.checked()) && diagnostics.observerFailures == 1 &&
          diagnostics.suppressedNotifications == 1 && diagnostics.errors.size() == 2 &&
          treeCause(diagnostics.errors.front().error, TreeError::INVALID_GEOMETRY),
        "observer throw/nested report retain the recoverable original failure and existing suppression counters");

  example::ReplayTerminal terminal{{}, 5000, SELECTOR_VIEWPORT};
  take(nested.scene.run(terminal));
  check(reports == 1, "observer throw/nested report leave the actual runner healthy without duplicate delivery");
}

void resumeSelectorAllocations() {
  allocationTest::remaining = -1;
}

void failOneSelectorAllocation() {
  allocationTest::remaining = 0;
  allocationTest::hook = resumeSelectorAllocations;
  allocationTest::hookAfter = 0;
}

void pendingOpenStagingAllocationFailure() {
  constexpr std::ptrdiff_t MAX_STAGING_ALLOCATIONS = 64;

  for (const bool reported : {false, true}) {
    bool observed{};

    for (std::ptrdiff_t allocation = 0; allocation < MAX_STAGING_ALLOCATIONS && !observed; ++allocation) {
      SelectorFixture f;
      std::size_t reports{};
      std::optional<ManagedError> failure;
      take(f.managed->onError([&](const ManagedDiagnostic &diagnostic) {
        ++reports;
        failure = diagnostic.error;
      }));
      take(f.app->tree().invalidate(f.opener.node(), Invalidation::LAYOUT));

      if (reported) {
        queueSelectorShortcut(f);
      } else {
        take(f.selector.requestOpen());
      }

      auto layout = captureSelectorLayout(*f.managed, *f.app);
      // One failure only: diagnostics/liveness checks retain their ordinary allocation behavior afterwards.
      allocationTest::hookAfter = allocation;
      allocationTest::hook = failOneSelectorAllocation;
      const auto prepared = f.managed->prepareViews(*f.app, layout);
      allocationTest::hook = nullptr;
      allocationTest::remaining = -1;

      // A failure in prepareViews admission precedes consumption; this check targets the deferred open attempt.
      if (!failure || !treeCause(*failure, TreeError::NO_MEMORY) || !failure->operation ||
          std::string_view(failure->operation) != "ThemeSelector") {
        continue;
      }

      observed = true;
      check(bool(prepared) == reported && reports == 1 && !f.open() && f.factories == 0 &&
              !take(f.selector.lastApply()) && take(f.selector.snapshot())->status == ui::ThemeSelectionStatus::IDLE,
            "deferred staging allocation failure keeps exact delivery policy and unpublished view/model/outcome");
      layout = captureSelectorLayout(*f.managed, *f.app);
      take(f.managed->prepareViews(*f.app, layout));
      check(reports == 1 && !f.open(), "failed staging request is consumed before its one diagnostic");
    }

    check(observed, "bounded pending-open staging check observes a typed allocation failure");
  }
}

class SelectorReplayTerminal final : public example::ReplayTerminal {
public:
  using ReplayTerminal::ReplayTerminal;
  std::function<void(TerminalRead &)> onRead;
  std::function<void()> onFrame;

  TerminalRead read(TerminalDeadline deadline, std::stop_token stop) override {
    auto result = ReplayTerminal::read(deadline, stop);

    if (!stop.stop_requested() && onRead) {
      onRead(result);
    }

    return result;
  }

  TerminalWrite flush(TerminalDeadline deadline, std::stop_token stop) override {
    auto result = ReplayTerminal::flush(deadline, stop);

    if (result.completed && !result.pending && onFrame) {
      onFrame();
    }

    return result;
  }
};

MouseInputEvent selectorMousePress(Application &app, Node<Widget> node) {
  const auto geometry = take(app.tree().inspect(node)).geometry;
  const auto visible = geometry.surface.intersection(geometry.clip);

  check(geometry.valid && !visible.empty(), "replay target has current visible mouse geometry");

  const auto point = visible.origin();

  return {point.x, point.y, MouseButton::LEFT, MouseAction::PRESS};
}

void ordinaryBlurOpeningThroughActualRunner() {
  constexpr SchedulerTime REPLAY_END = 5000;
  SelectorReplayTerminal terminal({}, REPLAY_END, SELECTOR_VIEWPORT);
  ui::SceneOptions options;
  ui::Ref<ThemeSelector> selector;
  ui::Ref<Dialog> view;
  ui::Ref<LineEdit> editor;
  ui::Ref<Label> status;
  ui::Ref<Button> opener;
  Application *app{};
  std::size_t frames{}, sentAtFrame{}, blurs{}, factories{}, reports{};
  unsigned stage{};
  bool admittedClosed{}, openedInFrame{}, previewInFrame{};
  std::optional<std::expected<void, ManagedError>> opened;

  options.clock = terminal.clock();

  auto scene = ui::scene(
    options,
    ui::vbox(ui::lineEdit(editor, "old", ui::LineEditConfig{.options = {.editMode = EditMode::ON_COMPLETION}}),
             ui::label(status, "Ready"),
             ui::button(opener, "Themes",
                        [&] {
                          opened.emplace(selector.requestOpen());
                          admittedClosed = bool(*opened) && !take(view.opened());
                        })),
    ui::themeSelector(selector, {{"red", "Red",
                                  [&] {
                                    ++factories;

                                    return theme();
                                  }}})
      .reference(view));

  scene.configure([&](ManagedScene &owner, Application &application) {
    app = &application;
    take(owner.onEditingFinished(editor.node(), [&](const EditingFinishedEvent &event) {
      if (event.reason == EditingFinishedReason::FOCUS_LOST) {
        ++blurs;
        take((status.text() = "After blur").result());
      }
    }));
    take(owner.onError([&](const ManagedDiagnostic &) {
      ++reports;
    }));
    take(owner.focus(editor.node()));
  });

  terminal.onFrame = [&] {
    ++frames;

    if (stage == 2 && take(view.opened())) {
      const auto apply = viewText(*app, view.node(), "Apply");
      const auto message = viewText(*app, view.node(), "Choose a theme to preview");

      openedInFrame = admittedClosed && blurs == 1 && factories == 0 && take(editor.text().get()) != "old" &&
                      take(status.text().get()) == "After blur" &&
                      selectorContains(app->tree(), view.node(), take(app->router().focused())) &&
                      !take(app->tree().inspect(apply)).enabled && take(app->tree().inspect(message)).visible;
    }

    if (stage == 3 && take(view.opened())) {
      const auto snapshot = take(selector.snapshot());
      const auto apply = viewText(*app, view.node(), "Apply");

      previewInFrame = snapshot->previewedId == "red" && take(app->tree().inspect(apply)).enabled &&
                       selectorContains(app->tree(), view.node(), take(app->router().focused()));
    }
  };
  terminal.onRead = [&](TerminalRead &result) {
    if (!frames) {
      return;
    }

    if (stage == 0) {
      result = {};
      result.events.emplace_back(PasteInputEvent{"new"});
      sentAtFrame = frames;
      stage = 1;
    } else if (stage == 1 && frames > sentAtFrame) {
      result = {};
      result.events.emplace_back(selectorMousePress(*app, opener.node()));
      stage = 2;
    } else if (stage == 2 && openedInFrame) {
      result = {};
      result.events.emplace_back(selectorMousePress(*app, viewText(*app, view.node(), "Red")));
      stage = 3;
    } else if (stage == 3 && previewInFrame) {
      stage = 4;
      app->requestStop();
    }
  };

  const auto completed = scene.run(terminal);

  std::cerr << "PRTLS-398 actual blur replay: stage=" << stage << "; frames=" << frames << "; blurs=" << blurs
            << "; factories=" << factories << "; reports=" << reports << '\n';
  check(completed && terminal.closed && stage == 4 && openedInFrame && previewInFrame && blurs == 1 && factories == 1 &&
          reports == 0,
        "actual runner edits, blurs and opens a visible focused selector, then paints its enabled Apply state");
}

class SelectorDocumentExecutor final : public BackgroundExecutor {
public:
  std::shared_ptr<BackgroundJob> job;
  std::size_t submissions{};
  std::uint64_t epoch{};

  std::expected<BackgroundTicket, BackgroundError> submit(std::unique_ptr<BackgroundJob> &input) override {
    if (job) {
      return std::unexpected(BackgroundError::WOULD_BLOCK);
    }

    ++submissions;
    job = std::move(input);

    return BackgroundTicket(job);
  }

  void service() noexcept override {
  }

  std::uint64_t capacityEpoch() const noexcept override {
    return epoch;
  }

  void runOne() {
    auto work = std::exchange(job, {});

    if (!work) {
      return;
    }

    std::expected<void, AsyncError> published;
    std::thread worker([&] {
      work->run(work->stopToken());
      published = work->publish();
    });

    worker.join();
    check(published || published.error() == AsyncError::CANCELLED || published.error() == AsyncError::CLOSED,
          "controlled document worker publishes or retires its own completion");
    ++epoch;
  }
};

void reportOnlyFailureContinuesPendingDocumentNavigation() {
  constexpr CellSize SMALL_VIEWPORT{20, 6};
  constexpr SchedulerTime REPLAY_END = 5000;
  constexpr std::size_t MAX_IDLE_TURNS = 16;
  SelectorDocumentExecutor executor;
  SelectorReplayTerminal terminal({}, REPLAY_END, SMALL_VIEWPORT);
  ui::SceneOptions options;
  ui::Ref<DocumentView> document;
  ui::Ref<ThemeSelector> selector;
  ui::Ref<Dialog> view;
  Application *app{};
  bool ready{}, queued{}, failureObserved{}, advanced{}, opened{}, pendingAtStop{};
  std::size_t reports{}, baselineSubmissions{}, idleTurns{};
  std::uint64_t visibleAtStop{};
  std::optional<ManagedError> failure;
  const auto text = std::make_shared<const std::string>(
    "zero\none\ntwo\nthree\nfour\nfive\nsix\nseven\neight\nnine\nten\neleven\ntwelve\n");

  options.clock = terminal.clock();
  options.application.backgroundExecutor = &executor;

  auto scene = ui::scene(options, ui::viewer(document, ui::document(text)),
                         ui::themeSelector(selector, {{"red", "Red", theme}}).reference(view));

  scene.configure([&](ManagedScene &owner, Application &application) {
    app = &application;
    take(owner.onError([&](const ManagedDiagnostic &diagnostic) {
      ++reports;
      failure = diagnostic.error;
    }));
    take(owner.focus(document.node()));
  });
  terminal.onFrame = [&] {
    const auto status = take(document.status());

    opened = opened || take(view.opened());

    if (!queued && !status.preparing && !status.error && status.visibleByteOffset == 0) {
      ready = true;
    }
  };
  terminal.onRead = [&](TerminalRead &result) {
    executor.runOne();

    if (!queued && ready) {
      baselineSubmissions = executor.submissions;
      check(document.scroll(1), "relative navigation is admitted on a prepared real document");
      result = {};
      result.events.emplace_back(KeyEvent{InputKey::CHARACTER, U'k', {.control = true}});
      result.events.emplace_back(KeyEvent{InputKey::CHARACTER, U't', {.control = true}});
      queued = true;
    } else if (queued && reports) {
      // A reported failed opening can produce no output bytes; observe the next completed runner cycle.
      failureObserved = true;

      const auto status = take(document.status());

      ++idleTurns;
      advanced = !status.preparing && !status.error && status.visibleByteOffset != 0;
      pendingAtStop = status.preparing;
      visibleAtStop = status.visibleByteOffset;

      if (advanced || idleTurns == MAX_IDLE_TURNS) {
        app->requestStop();
      }
    }
  };

  const auto completed = scene.run(terminal);

  executor.runOne();
  std::cerr << "PRTLS-398 sibling document: queued=" << queued << "; reports=" << reports
            << "; submissions=" << baselineSubmissions << "->" << executor.submissions << "; idle turns=" << idleTurns
            << "; pending=" << pendingAtStop << "; visible offset=" << visibleAtStop << "; advanced=" << advanced
            << '\n';
  check(completed && terminal.closed && queued && failureObserved && reports == 1 && failure &&
          treeCause(*failure, TreeError::INVALID_GEOMETRY) && !opened,
        "deferred shortcut fails once recoverably while a real document retains its positive viewport");
  check(advanced && executor.submissions > baselineSubmissions,
        "report-only completion resumes the pending sibling DocumentView navigation without another user event");
}

} // namespace

int main() try {
  ordinaryBlurOpeningThroughActualRunner();
  reportOnlyFailureContinuesPendingDocumentNavigation();
  pendingOpenStagingAllocationFailure();
  ordinaryBlurOpenAndRequest();
  requestImmediateTinyAndCoalescedFailure();
  pendingCancellationAndSynchronousOpen();
  pendingCompletionUsesCurrentModelAndFocusGuard();
  pendingShortcutKeepsReportOnlyPolicy();
  sparseCatalogConstructionParity();
  sparseCatalogAdmissionAndClearing();
  sparseViewConstructionParity();
  sparseResolverAndDisabledShortcut();
  ambientDialogDefaultsDoNotReinterpretSelector();
  defaultInitialAndDelegatedCommands();
  defaultInitialOrderingAndFactoryFailure();
  defaultCatalogRejectionAndMountRollback();
  initialFactoryRemovalNeverPublishes();
  initialFactoryTargetsItsOwnNestedScene();
  initialFactoryShortFailureStaysWithItsOwner();
  defaultAdmissionAllocationFailures();
  canonicalReferences();
  lifecycleAndAdmission();
  routedCancelAndSupersession();
  callbackAndCloseOutcome();
  outcomeAllocationAndRetirement();
  stagedOpenAndCloseFailure();
  pointerAndNarrowReveal();
  interactiveReportsAndObserverRetirement();
  shortcutRetirementDuringProjectionOom();
  finalSharedTargetAdmission();
  externalFactoryCannotApply();
  return 0;
} catch (const std::exception &failure) {
  allocationTest::remaining = -1;
  std::cerr << failure.what() << '\n';
  return 1;
}

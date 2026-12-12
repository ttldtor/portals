// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>
#include <portals/render.hpp>
#include <portals/ui.hpp>
#include <portals/ui_text_area.hpp>

#include <functional>
#include <source_location>
#include <stdexcept>
#include <string>
#include <utility>

namespace {
using namespace portals;

template <class T, class E>
T take(std::expected<T, E> value, std::source_location origin = std::source_location::current()) {
  INFO("checked call line=", origin.line());
  REQUIRE(value.has_value());

  if constexpr (!std::is_void_v<T>) {
    return std::move(*value);
  }
}

std::shared_ptr<FiniteTextDocument> document(std::string_view text) {
  return std::shared_ptr<FiniteTextDocument>(take(FiniteTextDocument::create(text)));
}

class TestClipboard final : public Clipboard {
public:
  std::string input;
  std::string output;
  std::function<void()> beforeRead;
  std::function<void()> afterWrite;
  std::optional<TreeError> readFailure;
  std::optional<TreeError> writeFailure;
  std::size_t reads{};
  std::size_t writes{};
  std::size_t readBound{};

  std::expected<std::string, TreeError> read(std::size_t maximum) override {
    ++reads;
    readBound = maximum;

    if (beforeRead) {
      beforeRead();
    }

    if (readFailure) {
      return std::unexpected(*readFailure);
    }

    return input;
  }

  std::expected<void, TreeError> write(std::string_view bytes) override {
    ++writes;
    output.assign(bytes);

    if (afterWrite) {
      afterWrite();
    }

    if (writeFailure) {
      return std::unexpected(*writeFailure);
    }

    return {};
  }
};

struct Fixture {
  std::shared_ptr<FiniteTextDocument> model;
  std::unique_ptr<Application> app = take(Application::create());
  std::unique_ptr<ManagedScene> scene = take(ManagedScene::create(*app));
  ui::Ref<TextArea> input;
  ui::Ref<Button> next;

  explicit Fixture(std::string_view text, ui::TextAreaConfig config = {}, std::optional<ui::Ref<TextArea>> second = {})
      : model(document(text)) {
    if (second) {
      take(ui::mount(*scene, ui::column(ui::textArea(input, model, std::move(config)), ui::textArea(*second, model),
                                        ui::button(next, "Next", [] {
                                        }))));
    } else {
      // Only a bound interactive control participates in router focus traversal.
      take(ui::mount(*scene, ui::column(ui::textArea(input, model, std::move(config)), ui::button(next, "Next", [] {
                                        }))));
    }

    take(scene->focus(input.node()));
    take(scene->prepare(*app, {40, 20}));
  }

  void event(const InputEvent &event) {
    take(app->router().dispatch(event));
  }

  void key(InputKey key, InputModifiers modifiers = {}, char32_t scalar = {}) {
    event(KeyEvent{key, scalar, modifiers, KeyAction::PRESS});
  }

  void control(char32_t scalar) {
    key(InputKey::CHARACTER, {.control = true}, scalar);
  }
};

} // namespace

TEST_CASE("cold TextArea owns initial bytes and snapshots survive edits and scene retirement") {
  ui::Ref<TextArea> input;
  std::string initial = "first\r\nsecond";
  auto recipe = ui::textArea(input, std::string_view(initial));

  initial.assign("overwritten caller storage");
  CHECK_FALSE(input.status());

  auto app = take(Application::create());
  auto scene = take(ManagedScene::create(*app));

  take(ui::mount(*scene, std::move(recipe)));

  const auto snapshot = take(input.textSnapshot());

  CHECK(snapshot.bytes == "first\r\nsecond");
  CHECK(snapshot.version.revision > 0);
  CHECK(snapshot.version.viewIdentity > 0);
  CHECK(take(input.status()).live);
  CHECK(take(input.insertText("prefix ")).accepted);
  CHECK(snapshot.bytes == "first\r\nsecond");
  CHECK(take(input.textSnapshot()).version.revision > snapshot.version.revision);

  scene.reset();

  CHECK(snapshot.bytes == "first\r\nsecond");
  CHECK_FALSE(input.status());
  CHECK_FALSE(input.textSnapshot());
  CHECK_FALSE(input.insertText("after retirement"));
}

TEST_CASE("routed Enter edits source while Tab moves focus and Ctrl Tab inserts a literal tab") {
  Fixture fixture("seed");

  take(fixture.input.setSelection({4, 4}));
  fixture.key(InputKey::ENTER);

  CHECK(fixture.model->text().bytes() == "seed\n");
  CHECK(fixture.app->router().focused() == fixture.input.node());

  fixture.key(InputKey::TAB);

  CHECK(fixture.app->router().focused() == fixture.next.node());
  CHECK(fixture.model->text().bytes() == "seed\n");

  take(fixture.scene->focus(fixture.input.node()));
  fixture.key(InputKey::TAB, {.control = true});

  CHECK(fixture.model->text().bytes() == "seed\n\t");
  CHECK(fixture.app->router().focused() == fixture.input.node());

  fixture.event(PasteInputEvent{"one\r\ntwo\n"});

  CHECK(fixture.model->text().bytes() == "seed\n\tone\r\ntwo\n");
}

TEST_CASE("Ref commands report one accepted direct edit and preserve shared history") {
  std::size_t callbacks{};
  std::size_t accepted{};
  ui::TextAreaConfig config;

  config.result = [&](const TextAreaResult &result) -> std::expected<void, TreeError> {
    ++callbacks;
    accepted += result.accepted ? 1 : 0;

    return {};
  };

  Fixture fixture("old", config);

  CHECK(take(fixture.input.insertText("new\n")).accepted);
  CHECK(callbacks == 1);
  CHECK(accepted == 1);
  CHECK(fixture.model->text().bytes() == "new\nold");
  CHECK(take(fixture.input.undo()).accepted);
  CHECK(fixture.model->text().bytes() == "old");
  CHECK(take(fixture.input.redo()).accepted);
  CHECK(fixture.model->text().bytes() == "new\nold");
  CHECK(take(fixture.input.clear()).accepted);
  CHECK(fixture.model->text().bytes().empty());
  CHECK(callbacks == 4);
  CHECK(accepted == 4);
}

TEST_CASE("a result callback cannot recursively admit another command on the same view") {
  ui::Ref<TextArea> input;
  std::optional<TreeError> nestedFailure;
  std::size_t callbacks{};
  ui::TextAreaConfig config;

  config.result = [&](const TextAreaResult &) -> std::expected<void, TreeError> {
    ++callbacks;
    const auto nested = input.insertText("forbidden");

    REQUIRE_FALSE(nested);
    nestedFailure = std::get<TreeError>(nested.error().cause);

    return {};
  };

  auto model = document("tail");
  auto app = take(Application::create());
  auto scene = take(ManagedScene::create(*app));

  take(ui::mount(*scene, ui::textArea(input, model, config)));

  const auto result = take(input.insertText("A"));

  CHECK(result.accepted);
  CHECK(result.hasValue());
  CHECK(callbacks == 1);
  CHECK(nestedFailure == TreeError::WOULD_BLOCK);
  CHECK(model->text().bytes() == "Atail");
}

TEST_CASE("the result callback may remove the current editor or retire the entire scene") {
  for (const bool retireScene : {false, true}) {
    INFO("retire whole scene=", retireScene);

    auto model = document("tail");
    auto app = take(Application::create());
    auto scene = take(ManagedScene::create(*app));
    ui::Ref<TextArea> input;
    std::size_t callbacks{};
    ui::TextAreaConfig config;

    config.result = [&](const TextAreaResult &result) -> std::expected<void, TreeError> {
      ++callbacks;
      REQUIRE(result.accepted);

      if (retireScene) {
        scene.reset();
      } else {
        take(scene->remove(input.node()));
      }

      return {};
    };

    take(ui::mount(*scene, ui::textArea(input, model, config)));

    const auto result = take(input.insertText("A"));

    CHECK(result.accepted);
    CHECK(callbacks == 1);
    CHECK(model->text().bytes() == "Atail");
    CHECK_FALSE(input.status());
  }
}

TEST_CASE("observer exceptions remain post acceptance presentation failures") {
  ui::TextAreaConfig config;

  config.result = [](const TextAreaResult &) -> std::expected<void, TreeError> {
    throw std::runtime_error("observer failed");
  };

  Fixture fixture("tail", config);
  const auto before = fixture.model->revision();
  const auto result = take(fixture.input.insertText("A"));

  CHECK(result.accepted);
  CHECK(result.presentationError == TreeError::CALLBACK_FAILED);
  CHECK_FALSE(result.documentError);
  CHECK(fixture.model->text().bytes() == "Atail");
  CHECK(fixture.model->revision() == before + 1);
}

TEST_CASE("Cut rejects stale offsets after clipboard code edits through another view or the model") {
  for (const bool throughView : {false, true}) {
    INFO("foreign mutation through view=", throughView);

    auto clipboard = std::make_shared<TestClipboard>();
    ui::Ref<TextArea> second;
    std::optional<TextAreaResult> observed;
    ui::TextAreaConfig config;

    config.clipboard = clipboard;
    config.result = [&](const TextAreaResult &result) -> std::expected<void, TreeError> {
      observed = result;

      return {};
    };

    Fixture fixture("abcdef", config, second);

    take(fixture.input.setSelection({5, 2}));
    observed.reset();
    clipboard->afterWrite = [&] {
      if (throughView) {
        CHECK(take(second.insertText("!")).accepted);
      } else {
        take(fixture.model->replace(0, 0, "!"));
      }
    };

    fixture.control(U'x');

    CHECK(clipboard->writes == 1);
    CHECK(clipboard->output == "cde");
    CHECK(fixture.model->text().bytes() == "!abcdef");
    REQUIRE(observed);
    CHECK_FALSE(observed->accepted);
    CHECK(observed->documentError == TextDocumentError::STALE);
  }
}

TEST_CASE("Paste rejects a stale insertion after clipboard read changes the model") {
  auto clipboard = std::make_shared<TestClipboard>();
  ui::TextAreaConfig config;
  std::optional<TextAreaResult> observed;

  config.clipboard = clipboard;
  config.result = [&](const TextAreaResult &result) -> std::expected<void, TreeError> {
    observed = result;

    return {};
  };

  Fixture fixture("abcdef", config);

  take(fixture.input.setSelection({3, 3}));
  observed.reset();
  clipboard->input = "paste\n";
  clipboard->beforeRead = [&] {
    take(fixture.model->replace(0, 0, "!"));
  };
  fixture.control(U'v');

  CHECK(clipboard->reads == 1);
  CHECK(fixture.model->text().bytes() == "!abcdef");
  REQUIRE(observed);
  CHECK_FALSE(observed->accepted);
  CHECK(observed->documentError == TextDocumentError::STALE);
}

TEST_CASE("missing and throwing clipboard services leave the document unchanged") {
  for (const bool missing : {false, true}) {
    INFO("clipboard absent=", missing);

    auto clipboard = std::make_shared<TestClipboard>();
    std::optional<TextAreaResult> observed;
    ui::TextAreaConfig config;

    if (!missing) {
      config.clipboard = clipboard;
      clipboard->beforeRead = [] {
        throw std::runtime_error("read failed");
      };
      clipboard->afterWrite = [] {
        throw std::runtime_error("write failed");
      };
    }

    config.result = [&](const TextAreaResult &result) -> std::expected<void, TreeError> {
      observed = result;

      return {};
    };

    Fixture fixture("original", config);

    take(fixture.input.setSelection({8, 0}));

    for (const auto command : {U'v', U'x'}) {
      observed.reset();
      fixture.control(command);

      CHECK(fixture.model->text().bytes() == "original");
      REQUIRE(observed);
      CHECK_FALSE(observed->accepted);
      CHECK(observed->presentationError == (missing ? TreeError::INVALID_ARGUMENT : TreeError::CALLBACK_FAILED));
    }
  }
}

TEST_CASE("readOnly gates mutation and clipboard effects while retaining copying") {
  auto clipboard = std::make_shared<TestClipboard>();
  ui::TextAreaConfig config;

  config.clipboard = clipboard;
  config.options.readOnly = true;

  Fixture fixture("a\r\nb", config);

  take(fixture.input.setSelection({4, 0}));
  fixture.control(U'c');

  CHECK(clipboard->writes == 1);
  CHECK(clipboard->output == "a\r\nb");

  fixture.control(U'x');
  fixture.control(U'v');
  fixture.key(InputKey::ENTER);
  fixture.event(PasteInputEvent{"new\n"});

  const auto rejected = take(fixture.input.insertText("programmatic view edit"));

  CHECK_FALSE(rejected.accepted);
  CHECK(rejected.presentationError == TreeError::WOULD_BLOCK);
  CHECK(clipboard->writes == 1);
  CHECK(clipboard->reads == 0);
  CHECK(fixture.model->text().bytes() == "a\r\nb");
  CHECK_FALSE(take(fixture.input.status()).canUndo);

  take(fixture.input.setReadOnly(false));
  CHECK(take(fixture.input.insertText("writable")).accepted);
  CHECK(fixture.model->text().bytes() == "writable");
}

TEST_CASE("immediately disabled TextArea refuses Ref edits before another prepare") {
  Fixture fixture("original");
  const auto before = fixture.model->revision();

  REQUIRE(take(fixture.input.status()).enabled);
  take(fixture.app->tree().setEnabled(fixture.input.node(), false));

  // No prepare/sync is allowed between this eligibility change and admission.
  const auto refused = fixture.input.insertText("forbidden");

  if (refused) {
    CHECK_FALSE(refused->accepted);
    CHECK(refused->presentationError == TreeError::WOULD_BLOCK);
  } else {
    CHECK(std::get<TreeError>(refused.error().cause) == TreeError::WOULD_BLOCK);
  }

  CHECK(fixture.model->revision() == before);
  CHECK(fixture.model->text().bytes() == "original");
}

TEST_CASE("Cut rechecks eligibility after clipboard code disables its editor") {
  auto clipboard = std::make_shared<TestClipboard>();
  std::optional<TextAreaResult> observed;
  std::optional<TreeError> reported;
  ui::TextAreaConfig config;

  config.clipboard = clipboard;
  config.result = [&](const TextAreaResult &result) -> std::expected<void, TreeError> {
    observed = result;

    return {};
  };

  Fixture fixture("abcdef", config);

  take(fixture.scene->onError([&](const ManagedDiagnostic &diagnostic) {
    if (const auto *cause = std::get_if<TreeError>(&diagnostic.error.cause)) {
      reported = *cause;
    }
  }));
  take(fixture.input.setSelection({5, 2}));

  const auto before = fixture.model->revision();

  observed.reset();
  clipboard->afterWrite = [&] {
    take(fixture.app->tree().setEnabled(fixture.input.node(), false));
  };
  fixture.control(U'x');

  CHECK(clipboard->writes == 1);
  CHECK(clipboard->output == "cde");
  CHECK(fixture.model->revision() == before);
  CHECK(fixture.model->text().bytes() == "abcdef");

  const bool refused =
    (observed && observed->presentationError == TreeError::WOULD_BLOCK) || reported == TreeError::WOULD_BLOCK;

  CHECK(refused);

  if (observed) {
    CHECK_FALSE(observed->accepted);
  }
}

TEST_CASE("clipboard service refusals and oversized reads retain their exact cause") {
  auto clipboard = std::make_shared<TestClipboard>();
  std::optional<TextAreaResult> observed;
  ui::TextAreaConfig config;

  config.clipboard = clipboard;
  config.options.maxClipboardBytes = 4;
  config.result = [&](const TextAreaResult &result) -> std::expected<void, TreeError> {
    observed = result;

    return {};
  };

  Fixture fixture("base", config);

  clipboard->readFailure = TreeError::CLOSED;
  fixture.control(U'v');

  REQUIRE(observed);
  CHECK(observed->presentationError == TreeError::CLOSED);
  CHECK_FALSE(observed->accepted);
  CHECK(clipboard->readBound == 4);
  CHECK(fixture.model->text().bytes() == "base");

  clipboard->readFailure.reset();
  clipboard->input = "oversized";
  fixture.control(U'v');

  REQUIRE(observed);
  CHECK(observed->presentationError == TreeError::WOULD_BLOCK);
  CHECK_FALSE(observed->accepted);
  CHECK(fixture.model->text().bytes() == "base");

  take(fixture.input.setSelection({4, 0}));
  clipboard->writeFailure = TreeError::WOULD_BLOCK;
  fixture.control(U'x');

  REQUIRE(observed);
  CHECK(observed->presentationError == TreeError::WOULD_BLOCK);
  CHECK_FALSE(observed->accepted);
  CHECK(fixture.model->text().bytes() == "base");
}

TEST_CASE("routed invalid paste preserves the exact model failure and source bytes") {
  std::optional<TextAreaResult> observed;
  ui::TextAreaConfig config;

  config.result = [&](const TextAreaResult &result) -> std::expected<void, TreeError> {
    observed = result;

    return {};
  };

  Fixture fixture("original", config);
  const auto before = fixture.model->revision();

  fixture.event(PasteInputEvent{std::string("\xff", 1)});

  REQUIRE(observed);
  CHECK_FALSE(observed->accepted);
  CHECK(observed->documentError == TextDocumentError::INVALID_TEXT);
  CHECK(fixture.model->revision() == before);
  CHECK(fixture.model->text().bytes() == "original");
  CHECK(take(fixture.input.textSnapshot()).bytes == "original");
}

TEST_CASE("external layout rejection requests one clearing repaint without a redraw loop") {
  class CountingSink final : public PaintContext {
  public:
    std::size_t textCommands{};

    std::expected<void, TreeError> submit(std::span<const RenderCommand> commands) override {
      for (const auto &command : commands) {
        textCommands += std::holds_alternative<TextCommand>(command) ? 1 : 0;
      }

      return {};
    }
  };

  ui::TextAreaConfig config;

  config.options.maxLines = 2;

  Fixture fixture("first\nsecond", config);
  CountingSink sink;
  const auto bounds = take(CellRect::from({}, {40, 20}));

  take(fixture.app->tree().frame([&] {
    take(layoutTree(fixture.app->tree(), fixture.app->root(), bounds, bounds));
    take(fixture.app->tree().paint(fixture.input.node(), sink));
  }));

  REQUIRE(sink.textCommands > 0);
  REQUIRE(take(fixture.input.status()).prepared);
  take(fixture.app->tree().consumeFrameRequest());
  REQUIRE(take(fixture.app->tree().consumeFrameRequest()) == Invalidation::NONE);

  // The shared document does not invalidate this UI tree on its own. Service
  // must retire the old prepared pixels even when rebuilding their layout fails.
  take(fixture.model->replace(0, 0, "extra\nrow\n"));
  REQUIRE(take(fixture.app->tree().consumeFrameRequest()) == Invalidation::NONE);
  take(fixture.scene->afterDispatch(*fixture.app));

  CHECK(take(fixture.app->tree().consumeFrameRequest()) == Invalidation::PAINT);

  const auto rejected = take(fixture.input.status());

  CHECK_FALSE(rejected.prepared);
  CHECK(rejected.result.presentationError.has_value());
  CHECK_FALSE(rejected.result.accepted);

  // The same unsupported source should remain usable through plain model
  // observation; repeated service is not permission to repaint forever.
  take(fixture.scene->afterDispatch(*fixture.app));

  CHECK(take(fixture.app->tree().consumeFrameRequest()) == Invalidation::NONE);
}

TEST_CASE("resource TextArea applies text readOnly sizing history and text limits") {
  ui::SceneResourceOptions options;

  options.format = ui::SceneResourceFormat::CONFIGURATION;

  auto owner = ui::scene("scene{TextArea#editor{text=\"a\\nb\" readOnly=true width=17 height=3 "
                         "history{enabled=false} limits{maxInputBytes=8}}}",
                         options);
  auto input = owner.get<TextArea>("editor");
  SizePolicy actual;

  owner.configure([&](ManagedScene &, Application &app) {
    take(app.tree().read(input.node(), [&](const TextArea &widget) {
      actual = widget.sizePolicy();
    }));
  });
  take(owner.prepareChecked());

  CHECK(take(input.textSnapshot()).bytes == "a\nb");
  CHECK(take(input.status()).readOnly);
  CHECK(actual.width.preferred == 17);
  CHECK(actual.height.preferred == 3);

  take(input.setReadOnly(false));
  CHECK(take(input.insertText("x")).accepted);
  CHECK_FALSE(take(input.status()).canUndo);

  const auto rejected = take(input.insertText("123456"));

  CHECK_FALSE(rejected.accepted);
  CHECK(rejected.documentError == TextDocumentError::INVALID_TEXT);
  CHECK(take(input.textSnapshot()).bytes == "xa\nb");
}

TEST_CASE("explicit shared documents reject conflicting context text history and limits atomically") {
  for (const auto setting : {0, 1, 2}) {
    INFO("conflicting property kind=", setting);

    auto model = document("authoritative");
    const auto before = model->revision();
    ui::ControlSettings settings;

    if (setting == 0) {
      settings.text = TextValue("authoritative");
    } else if (setting == 1) {
      settings.history.enabled = false;
    } else {
      settings.limits.maxInputBytes = 100;
    }

    ui::ControlContext controls;

    controls.defaults("TextArea", settings);

    ui::Ref<TextArea> input;
    auto owner = ui::scene(ui::textArea(input, model), {.controls = controls});
    const auto rejected = owner.prepareChecked();

    CHECK_FALSE(rejected);
    CHECK(model->text().bytes() == "authoritative");
    CHECK(model->revision() == before);
    CHECK_FALSE(model->canUndo());
    CHECK_FALSE(input.status());
  }
}

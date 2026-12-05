// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include "../src/widgets/input_mask_state.hpp"
#include <portals/background.hpp>
#include <portals/input_mask.hpp>
#include <portals/masked_input.hpp>
#include <portals/ui.hpp>

#include <cstdlib>
#include <iostream>
#include <type_traits>

namespace {
using namespace portals;
static_assert(std::is_nothrow_copy_constructible_v<ui::TextProperty>);
static_assert(std::is_nothrow_move_constructible_v<ui::TextProperty>);

int failures{};

void check(bool condition, const char *message) {
  if (!condition) {
    ++failures;
    std::cerr << message << '\n';
  }
}

template <class T, class E>
T take(std::expected<T, E> result, std::source_location at = std::source_location::current()) {
  if (!result) {
    std::cerr << "fixture admission failed at " << at.line() << '\n';
    std::exit(2);
  }
  if constexpr (!std::is_void_v<T>) {
    return std::move(*result);
  }
}

void compilationAndUnicode() {
  const auto mask = take(InputMask::compile("AA-99X"));
  check(mask.check(take(GraphemeText::from("e\xcc\x81\xe7\x95\x8c-12\xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x92\xbb")))
          .has_value(),
        "Unicode letter plus marks, CJK and one ZWJ emoji use actual graphemes");
  check(!mask.check(take(GraphemeText::from("12-123"))), "letter slots reject ASCII digits");
  check(!take(InputMask::compile("9")).check(take(GraphemeText::from("\xd9\xa1"))),
        "digit slot is ASCII without silent Unicode normalization");
  check(!take(InputMask::compile("X")).check(take(GraphemeText::from("\xc2\xa0"))), "nonblank rejects NBSP");
  check(!take(InputMask::compile("A")).check(take(GraphemeText::from("\xcc\x81"))), "letter needs a base letter");
  check(take(InputMask::compile("\\A9")).check(take(GraphemeText::from("A1"))).has_value(), "escaped token is literal");
  const auto optional = InputMask::compile("0");
  const auto dangling = InputMask::compile("9\\");
  check(!optional && optional.error().code == MaskError::UNSUPPORTED_TOKEN, "unsupported optional token is typed");
  check(!dangling && dangling.error().patternOffset == 1 && dangling.error().code == MaskError::DANGLING_ESCAPE,
        "dangling escape retains exact pattern position");
  check(!InputMask::compile("---") && !InputMask::compile(""), "empty/all-literal pattern rejects");
  const auto bounded = InputMask::compile("999", {32, 2});
  check(!bounded && bounded.error().code == MaskError::TOKEN_LIMIT && bounded.error().patternOffset == 2,
        "actual token bound is checked separately from grapheme decoding");
}

void preparedEdits() {
  const auto mask = take(InputMask::compile("9999-99-99"));
  const auto empty = take(GraphemeText::from(""));
  auto paste = take(detail::InputMaskAccess::prepare(mask, empty, 0, 0, "20260703", TextHistoryKind::PASTE, {}, {}));
  check(paste.text == "2026-07-03" && paste.cursor == 10, "raw paste prepares data and separators together");
  auto formatted =
    take(detail::InputMaskAccess::prepare(mask, empty, 0, 0, "2026-07-03", TextHistoryKind::PASTE, {}, {}));
  check(formatted.text == paste.text, "formatted paste does not duplicate separators");
  auto wrong = take(detail::InputMaskAccess::prepare(mask, empty, 0, 0, "2026/07/03", TextHistoryKind::PASTE, {}, {}));
  check(wrong.text == "2026/07/03", "wrong formatted paste remains visible without partial rewrite");
  const auto prefix = take(GraphemeText::from("202"));
  auto typing = take(detail::InputMaskAccess::prepare(mask, prefix, 3, 3, "6", TextHistoryKind::TYPING, {}, {}));
  check(typing.text == "2026-" && typing.cursor == 5, "typing fourth digit includes its literal in one candidate");
  const auto separated = take(GraphemeText::from("2026-"));
  auto backward = take(detail::InputMaskAccess::prepare(mask, separated, 4, 5, "", TextHistoryKind::BACKSPACE, {}, {}));
  check(backward.text == "202" && backward.cursor == 3, "backspace crosses literal and previous data together");
  const auto complete = take(GraphemeText::from("2026-07-03"));
  auto forward =
    take(detail::InputMaskAccess::prepare(mask, complete, 4, 5, "", TextHistoryKind::FORWARD_DELETE, {}, {}));
  check(forward.text == "20267-03" && forward.cursor == 4, "delete crosses literal and next data without refilling");
}

struct Fixture {
  std::unique_ptr<Scheduler> scheduler = take(Scheduler::create());
  std::unique_ptr<WidgetTree> tree = take(WidgetTree::create(*scheduler));
  Node<Widget> root = take(tree->root());
  std::unique_ptr<EventRouter> router = take(EventRouter::create(*tree));
  Node<MaskedInput> node;
  std::shared_ptr<Property<std::string>> model;
  std::vector<LineEditResult> results;
  int editedEvents{};
  std::optional<LineEditBinding> binding;
  std::function<void(LineEditResult)> callback;

  explicit Fixture(std::string initial = {}, EditMode mode = EditMode::IMMEDIATE, bool readOnly = false,
                   std::string_view pattern = "99-99", TextLimits limits = {4096, 4096, 4096, 8192},
                   std::shared_ptr<Clipboard> clipboard = {}) {
    LineEditOptions options;
    options.editMode = mode;
    options.readOnly = readOnly;
    options.limits = limits;
    node = take(tree->emplace<MaskedInput>(root, options));
    model = take(Property<std::string>::create(*tree, root, std::move(initial), Invalidation::LAYOUT));
    binding.emplace(take(bindMaskedInput(
      *tree, *router, node, model, take(InputMask::compile(pattern)),
      [this](LineEditResult result) {
        results.push_back(result);
        auto observe = callback;
        if (observe) {
          observe(std::move(result));
        }
      },
      std::move(clipboard), {},
      LineEditEvents{[this](const TextEditedEvent &) {
                       ++editedEvents;
                     },
                     {}})));
  }

  std::string draft() {
    std::string text;
    take(tree->read(node, [&](const MaskedInput &edit) {
      text = edit.text().bytes();
    }));
    return text;
  }

  void paste(std::string bytes) {
    take(router->dispatch(PasteInputEvent{std::move(bytes)}));
  }

  void command(Action action, bool shift = false) {
    take(router->invoke(node, ActionEvent{action, {.shift = shift}}));
  }
};

void nativePasteAndHistory() {
  Fixture fixture;
  fixture.paste("1234");
  check(fixture.draft() == "12-34", "real editor formats raw paste before the one history acceptance");
  check(take(fixture.model->snapshot())->value == "12-34", "complete prepared paste publishes exact formatted value");
  take(fixture.binding->undo());
  check(fixture.draft().empty() && take(fixture.model->snapshot())->value == "12-34",
        "one undo restores empty draft without publishing incomplete value");
  take(fixture.binding->redo());
  check(fixture.draft() == "12-34", "one redo restores the whole prepared edit including literals");
}

void multiLiteralTyping() {
  Fixture typed({}, EditMode::IMMEDIATE, false, "9-/9");

  take(typed.router->dispatch(TextInputEvent{U'1'}));
  take(typed.binding->stopGrouping());

  const auto before = take(typed.model->snapshot());

  take(typed.router->dispatch(TextInputEvent{U'-'}));
  take(typed.router->dispatch(TextInputEvent{U'/'}));
  check(typed.draft() == "1-/" && typed.editedEvents == 1 && take(typed.model->snapshot()) == before,
        "confirming different generated literals changes neither draft, delta notifications nor source");
  take(typed.binding->undo());
  check(typed.draft().empty(), "consumed literal keys do not create history operations");
  take(typed.binding->redo());
  check(typed.draft() == "1-/", "redo restores the one real data edit and its complete literal run");

  const auto afterHistory = typed.editedEvents;

  take(typed.router->dispatch(TextInputEvent{U'2'}));

  Fixture pasted({}, EditMode::IMMEDIATE, false, "9-/9");

  pasted.paste("1-/2");
  check(typed.draft() == pasted.draft() && take(typed.model->snapshot())->value == "1-/2" &&
          typed.editedEvents == afterHistory + 1 && take(typed.model->snapshot())->revision == before->revision + 1,
        "formatted scalar typing matches paste and publishes only its real completed update");

  Fixture ambiguous({}, EditMode::IMMEDIATE, false, "9-/X");

  take(ambiguous.router->dispatch(TextInputEvent{U'1'}));
  take(ambiguous.router->dispatch(TextInputEvent{U'-'}));
  check(ambiguous.draft() == "1-/-" && take(ambiguous.model->snapshot())->value == "1-/-",
        "a run character admitted by the next X slot remains real data");
}

void scalarCompositionAcrossLiterals() {
  const std::string accented = "e\xcc\x81";
  Fixture typed({}, EditMode::IMMEDIATE, false, "A-9");

  take(typed.router->dispatch(TextInputEvent{U'e'}));
  take(typed.binding->stopGrouping());
  take(typed.router->dispatch(TextInputEvent{U'\u0301'}));

  check(typed.draft() == accented + "-" && take(typed.model->snapshot())->value.empty(),
        "a separately entered combining scalar extends its letter across the inserted separator");
  take(typed.tree->read(typed.node, [&](const MaskedInput &edit) {
    check(edit.cursor() == accented.size() + 1 && edit.anchor() == edit.cursor(),
          "composition keeps both caret endpoints at the real boundary after the literal run");
  }));

  take(typed.binding->undo());
  check(typed.draft() == "e-", "one undo restores the pre-composition text and separator");
  take(typed.binding->redo());
  check(typed.draft() == accented + "-", "one redo restores the exact combined cluster without reformatting");
  take(typed.binding->stopGrouping());
  take(typed.router->dispatch(TextInputEvent{U'9'}));

  check(typed.draft() == accented + "-9" && take(typed.model->snapshot())->value == accented + "-9",
        "the following scalar fills the next slot and publishes the exact decomposed value");
  take(typed.binding->undo());
  check(typed.draft() == accented + "-" && take(typed.model->snapshot())->value == accented + "-9",
        "undo to an incomplete combined draft retains the last complete source");
  take(typed.binding->redo());
  check(typed.draft() == accented + "-9", "redo restores the complete combined candidate");

  Fixture pasted({}, EditMode::IMMEDIATE, false, "A-9");

  pasted.paste(accented + "9");
  check(pasted.draft() == typed.draft() &&
          take(pasted.model->snapshot())->value == take(typed.model->snapshot())->value,
        "scalar entry and a paste containing the complete grapheme produce identical source bytes");

  Fixture run({}, EditMode::IMMEDIATE, false, "A--9");

  take(run.router->dispatch(TextInputEvent{U'e'}));
  take(run.router->dispatch(TextInputEvent{U'\u0301'}));
  take(run.router->dispatch(TextInputEvent{U'9'}));
  check(run.draft() == accented + "--9", "composition crosses the whole mapped literal run");

  Fixture digit("1-2", EditMode::IMMEDIATE, false, "9-9");

  digit.command(Action::MOVE_HOME);
  digit.command(Action::MOVE_RIGHT);
  digit.command(Action::MOVE_RIGHT);
  take(digit.router->dispatch(TextInputEvent{U'\u0301'}));
  check(digit.draft() == "1-\xcc\x81"
                         "2" &&
          take(digit.model->snapshot())->value == "1-2",
        "a composed non-ASCII digit cannot enter a 9 slot; the ordinary wrong draft remains visible");

  Fixture nonjoining("e-1", EditMode::IMMEDIATE, false, "A-9");

  nonjoining.command(Action::MOVE_HOME);
  nonjoining.command(Action::MOVE_RIGHT);
  nonjoining.command(Action::MOVE_RIGHT);
  take(nonjoining.router->dispatch(TextInputEvent{U'x'}));
  check(nonjoining.draft() == "e-x1" && take(nonjoining.model->snapshot())->value == "e-1",
        "a nonjoining scalar stays at the requested insertion point");

  Fixture selection("e-1", EditMode::IMMEDIATE, false, "A-9");

  selection.command(Action::MOVE_HOME);
  selection.command(Action::MOVE_RIGHT);
  selection.command(Action::MOVE_RIGHT);
  selection.command(Action::MOVE_RIGHT, true);
  take(selection.router->dispatch(TextInputEvent{U'\u0301'}));
  check(selection.draft() == "e-\xcc\x81" && take(selection.model->snapshot())->value == "e-1",
        "selection replacement does not redirect input into an unselected preceding slot");
}

void draftModesAndSources() {
  for (auto mode : {EditMode::IMMEDIATE, EditMode::ON_COMPLETION, EditMode::EXPLICIT}) {
    Fixture fixture({}, mode);
    fixture.paste("1Q");
    check(fixture.draft() == "1Q" && take(fixture.model->snapshot())->value.empty(),
          "wrong well-formed input stays visible without publication in every mode");
    take(fixture.binding->clear());
    fixture.paste("1234");
    check(take(fixture.model->snapshot())->value == (mode == EditMode::IMMEDIATE ? "12-34" : ""),
          "existing EditMode determines publication after prepared mask acceptance");
    fixture.command(Action::ACTIVATE);
    check(fixture.results.back().commit && take(fixture.model->snapshot())->value == "12-34",
          "explicit completion publishes one exact formatted source receipt");
    take(fixture.binding->clear());
    fixture.command(Action::ACTIVATE);
    check(fixture.draft().empty() && take(fixture.model->snapshot())->value == "12-34" &&
            fixture.results.back().status == LineEditStatus::VALIDATION_FAILED,
          "user clear is incomplete draft, never an external unset write or fake no-op commit");
    take(fixture.model->set("56-78"));
    fixture.command(Action::ACTIVATE);
    check(fixture.results.back().status == LineEditStatus::CONFLICT, "newer external revision wins over a dirty draft");
    fixture.command(Action::CANCEL);
    check(fixture.draft() == "56-78", "Escape adopts the latest admitted source without rollback");
    take(fixture.model->set(""));
    take(syncMaskedInput(*fixture.binding, take(fixture.router->focused())));
    check(fixture.draft().empty(), "direct external empty is the explicit admitted unset baseline");
  }
  Fixture source("12-34");
  take(source.model->set("12/34"));
  const auto failed = syncMaskedInput(*source.binding, take(source.router->focused()));
  check(!failed && failed.error().mask && failed.error().mask->code == MaskError::SOURCE_NOT_ACCEPTABLE &&
          failed.error().mask->valueOffset == 2 && failed.error().mask->patternOffset == 2 &&
          source.draft() == "12-34" && take(source.model->snapshot())->value == "12/34",
        "external source mismatch has owning exact offsets without adoption or overwrite");
  source.command(Action::CANCEL);
  check(source.results.back().status == LineEditStatus::FAILED && source.results.back().mask &&
          source.results.back().mask == failed.error().mask && source.draft() == "12-34" &&
          take(source.model->snapshot())->value == "12/34",
        "Escape retains the typed invalid latest source cause without adopting or rolling it back");
  take(source.model->set("90-12"));
  take(syncMaskedInput(*source.binding, take(source.router->focused())));
  check(source.draft() == "90-12" && failed.error().mask->valueOffset == 2,
        "writer repair admits a new baseline; stored mask error does not borrow old source bytes");
}

void deletionUnicodeAndAtomicFailure() {
  Fixture prefix;
  prefix.paste("12");
  check(prefix.draft() == "12-", "real typing/paste accepts its literal in the same candidate");
  take(prefix.router->dispatch(TextInputEvent{U'-'}));
  check(prefix.draft() == "12-", "typing an already inserted unambiguous separator is a no-op");
  prefix.command(Action::ERASE_BACKWARD);
  check(prefix.draft() == "1", "real backspace crosses a separator and preceding data");
  Fixture forward("12-34");
  forward.command(Action::MOVE_HOME);
  forward.command(Action::MOVE_RIGHT);
  forward.command(Action::MOVE_RIGHT);
  forward.command(Action::ERASE_FORWARD);
  check(forward.draft() == "124" && take(forward.model->snapshot())->value == "12-34",
        "real Delete crosses separator and next data while retaining committed value");
  Fixture unicode({}, EditMode::IMMEDIATE, false, "AA-9X");
  const std::string letters = "e\xcc\x81\xe7\x95\x8c";
  const std::string emoji = "\xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x92\xbb";
  unicode.paste(letters + "1" + emoji);
  check(unicode.draft() == letters + "-1" + emoji,
        "real source preserves combining/CJK/ZWJ bytes without normalization");
  unicode.command(Action::MOVE_LEFT);
  unicode.command(Action::MOVE_LEFT, true);
  take(unicode.tree->read(unicode.node, [&](const MaskedInput &edit) {
    check(edit.cursor() == letters.size() + 1 && edit.anchor() == letters.size() + 2,
          "selection endpoints are actual byte boundaries of complete graphemes");
  }));
  unicode.paste("2");
  check(unicode.draft() == letters + "-2" + emoji, "selection replacement does not split adjacent Unicode clusters");
  Fixture bounded({}, EditMode::IMMEDIATE, false, "99-99", {4, 4, 4, 8});
  const auto baseline = take(bounded.model->snapshot());
  bounded.paste("1234");
  check(bounded.draft().empty() && take(bounded.model->snapshot()) == baseline && !bounded.binding->canUndo() &&
          bounded.results.back().status == LineEditStatus::LIMIT_EXCEEDED &&
          bounded.results.back().text == TextError{TextErrorKind::INPUT_LIMIT, 0},
        "expanded candidate exceeding limits rejects atomically before any history/source publication");
  bounded.paste(std::string(1, '\xff'));
  check(bounded.draft().empty() && bounded.results.back().status == LineEditStatus::INVALID_TEXT &&
          bounded.results.back().text && bounded.results.back().text->kind == TextErrorKind::INVALID_UTF8,
        "real malformed UTF-8 retains original typed text cause and no accepted edit");
  Fixture readOnly("12-34", EditMode::IMMEDIATE, true);
  readOnly.paste("9999");
  readOnly.command(Action::ERASE_BACKWARD);
  check(readOnly.draft() == "12-34" && !readOnly.binding->clear(), "read-only blocks user paste, deletion and clear");
}

void validationRetiresCustomEditor() {
  for (bool explicitCheck : {false, true}) {
    for (bool editorOnly : {false, true}) {
      auto app = take(Application::create());
      auto owner = take(ManagedScene::create(*app));
      auto model = take(owner->state(std::string("old")));
      ui::Ref<LineEdit> editor;
      ui::Ref<FormField> field;
      int legacyCalls{};
      std::vector<LineEditResult> results;
      ui::LineEditConfig options;

      options.options.editMode = EditMode::EXPLICIT;
      options.validate = [&](std::string_view) {
        ++legacyCalls;
        return true;
      };
      options.result = [&](LineEditResult result) -> std::expected<void, TreeError> {
        results.push_back(std::move(result));
        return {};
      };

      take(ui::mount(*owner, ui::formField("Code", ui::lineEdit(editor, model, std::move(options)),
                                           ui::FormFieldConfig{.validate =
                                                                 [&](std::string_view) {
                                                                   take(app->tree().remove(
                                                                     editorOnly ? Node<Widget>(editor.node())
                                                                                : Node<Widget>(field.node())));
                                                                   return FieldValidation::valid();
                                                                 }})
                               .reference(field)));

      take(app->router().dispatch(PasteInputEvent{"new"}));

      const auto before = take(model.snapshot());

      if (explicitCheck) {
        const auto checked = field.validate();
        check(!checked && std::get<TreeError>(checked.error().cause) == TreeError::STALE_NODE,
              "explicit validation preserves retirement as a technical node error");
      } else {
        (void)app->router().invoke(editor.node(), ActionEvent{Action::ACTIVATE});
        check(!results.empty() && results.back().status == LineEditStatus::FAILED &&
                results.back().error == TreeError::STALE_NODE,
              "confirmation retains its exact retirement failure after the first rule");
      }

      check(legacyCalls == 0 && take(model.snapshot()) == before,
            "retired custom editor never reaches the second validator or publishes its candidate");
    }
  }

  auto app = take(Application::create());
  auto owner = take(ManagedScene::create(*app));
  ui::Ref<LineEdit> editor;
  ui::Ref<FormField> field;
  int legacyCalls{};
  ui::LineEditConfig options;

  options.options.editMode = EditMode::EXPLICIT;
  options.validate = [&](std::string_view) {
    ++legacyCalls;
    return true;
  };
  take(ui::mount(*owner, ui::formField("Code", ui::lineEdit(editor, "old", std::move(options)),
                                       ui::FormFieldConfig{.validate =
                                                             [&](std::string_view) {
                                                               owner.reset();
                                                               return FieldValidation::valid();
                                                             }})
                           .reference(field)));
  take((editor.text() = "new").result());

  const auto checked = field.validate();

  check(!owner && !checked && std::get<TreeError>(checked.error().cause) == TreeError::CLOSED && legacyCalls == 0,
        "scene retirement between validation callbacks returns CLOSED without invoking the legacy rule");
}

void callbackRetirementAndManagedObservation() {
  Fixture fixture;
  fixture.callback = [&](LineEditResult) {
    fixture.binding.reset();
  };
  fixture.paste("1234");
  check(!fixture.binding && take(fixture.model->snapshot())->value == "12-34",
        "result callback may destroy binding after its exact commit without use-after-free");
  auto app = take(Application::create());
  auto owner = take(ManagedScene::create(*app));
  auto model = take(owner->state(std::string{}));
  ui::Ref<MaskedInput> code;
  take(ui::mount(*owner, ui::maskedInput(code, "99-99", model).placeholder("12-34").id("code")));
  int deltas{};
  take(owner->onTextEdited(code.node(), [&](const TextEditedEvent &) {
    ++deltas;
  }));
  take(app->router().dispatch(PasteInputEvent{"1234"}));
  check(take(code.text().get()) == "12-34" && take(code.committedText().snapshot()).bytes() == "12-34" && deltas == 1,
        "typed Ref exposes the one draft/source and exactly one accepted user delta");
  take(model.set("wrong"));
  const auto rejected = code.committedText().snapshot();
  check(!rejected && rejected.error().mask && rejected.error().mask->code == MaskError::SOURCE_NOT_ACCEPTABLE,
        "managed committed observation preserves the typed external mask failure");
  take(model.set("56-78"));
  take(owner->prepare(*app, {30, 4}));
  take(owner->onTextEdited(code.node(), [&](const TextEditedEvent &) {
    owner.reset();
  }));
  take(app->router().dispatch(PasteInputEvent{"9"}));
  check(!owner, "typed accepted-draft callback can destroy the managed scene while the editor state is pinned");
}

void proxyRetirementDuringMutation() {
  for (bool sourceFailure : {false, true}) {
    auto app = take(Application::create());
    auto owner = take(ManagedScene::create(*app));
    auto model = take(owner->state(std::string("12-34")));
    ui::Ref<MaskedInput> code;

    take(ui::mount(*owner, ui::maskedInput(code, "99-99", model)));

    auto proxy = std::make_unique<ui::TextProperty>(code.text());
    int reports{};

    take(owner->onError([&](const ManagedDiagnostic &) {
      ++reports;
      proxy.reset();
    }));

    if (sourceFailure) {
      take(model.set("wrong"));
    }

    const auto failed = proxy->set(sourceFailure ? std::string_view("56-78") : std::string_view("\xff", 1));
    const auto result = failed.result();

    check(!proxy && reports == 1 && !result,
          "synchronous error observer may delete the caller's proxy while its owning result survives");
    check(sourceFailure ? result.error().mask && result.error().mask->code == MaskError::SOURCE_NOT_ACCEPTABLE
                        : result.error().text && result.error().text->kind == TextErrorKind::INVALID_UTF8,
          "proxy retirement retains the exact original source or text error");
    check(take(model.snapshot())->value == (sourceFailure ? "wrong" : "12-34"),
          "reporting a rejected mutation never overwrites its source");
  }

  auto app = take(Application::create());
  auto owner = take(ManagedScene::create(*app));
  ui::Ref<MaskedInput> code;
  std::unique_ptr<ui::TextProperty> proxy;

  take(ui::mount(*owner, ui::formField("Code", ui::maskedInput(code, "99-99"),
                                       ui::FormFieldConfig{.validate = [&](std::string_view) {
                                         proxy.reset();
                                         return FieldValidation::valid();
                                       }})));

  proxy = std::make_unique<ui::TextProperty>(code.text());

  const auto accepted = proxy->set("12-34");

  check(!proxy && accepted.result() && take(code.committedText().snapshot()).bytes() == "12-34",
        "publication validator may retire the proxy before the library saves its successful result");

  struct Resolver {
    std::unique_ptr<ui::TextProperty> *proxy;
    int *copies;
    int calls{};

    Resolver(std::unique_ptr<ui::TextProperty> &value, int &count) : proxy(&value), copies(&count) {
    }

    Resolver(const Resolver &other) : proxy(other.proxy), copies(other.copies), calls(other.calls) {
      ++*copies;
    }

    std::expected<std::string, TextResourceError> operator()(std::string_view) {
      ++calls;
      proxy->reset();
      return calls == 1 ? "56-78" : "90-12";
    }
  };

  int copies{};
  ui::TextResolver resolver = Resolver(proxy, copies);

  proxy = std::make_unique<ui::TextProperty>(code.text(std::move(resolver)));

  auto sharedObservation = *proxy;
  const auto previousCopies = copies;
  const auto resolved = proxy->set(i18n("code"));
  const auto resolvedAgain = sharedObservation.set(i18n("code"));

  check(!proxy && resolved.result() && resolvedAgain.result() && copies == previousCopies &&
          take(code.text().get()) == "90-12",
        "owning operation pins the existing shared resolver without copying or resetting its mutable functor");

  std::optional<ui::TextProperty> nested;

  take(owner->onError([&](const ManagedDiagnostic &) {
    proxy.reset();
  }));

  proxy = std::make_unique<ui::TextProperty>(
    code.text([&](std::string_view) -> std::expected<std::string, TextResourceError> {
      nested.emplace(proxy->set("78-90"));
      return "34-56";
    }));

  const auto outer = proxy->set(i18n("code"));

  check(!proxy && outer.result() && nested && !nested->result() &&
          std::get<TreeError>(nested->result().error().cause) == TreeError::WOULD_BLOCK &&
          take(code.text().get()) == "34-56",
        "proxy retirement revokes every active nested stack guard without losing either owning operation result");

  const auto invalidConcat = code.text() + std::string_view("\xff", 1);

  proxy = std::make_unique<ui::TextProperty>(code.text());

  const auto concat = *proxy = invalidConcat;

  check(!proxy && !concat.result() && concat.result().error().text &&
          concat.result().error().text->kind == TextErrorKind::INVALID_UTF8 && take(code.text().get()) == "34-56",
        "failed owning concatenation uses the same proxy retirement guard and retains its original cause");
}

void resultRetirementDuringResolve() {
  for (bool fail : {false, true}) {
    auto app = take(Application::create());
    auto owner = take(ManagedScene::create(*app));
    ui::Ref<Label> label;

    take(ui::mount(*owner, ui::label(label, "left")));

    std::unique_ptr<ui::TextResult> held;
    auto right = std::make_unique<TextValue>(i18n("suffix"));

    held = std::make_unique<ui::TextResult>(
      label.text([&, fail](std::string_view key) -> std::expected<std::string, TextResourceError> {
        const bool failed = fail;

        held.reset();
        right.reset();
        check(key == "suffix", "resolver key is borrowed from the owned right-hand expression");

        if (failed) {
          return std::unexpected(TextResourceError::MISSING_RESOURCE);
        }

        return "right";
      }) +
      std::string_view{});

    const auto result = (*held + *right).result();

    check(!held && !right &&
            (fail ? !result && result.error().resource == TextResourceError::MISSING_RESOURCE
                  : result && result->bytes() == "leftright"),
          "saved concatenation pins its left text, resolver and origin through successful and failed resolution");
  }
}

void retiredProxyCollectorReceipt() {
  ui::Ref<MaskedInput> code;
  ManagedState<std::string> model;
  std::unique_ptr<ui::TextProperty> proxy;
  std::optional<ManagedError> returned;
  int reports{};
  auto scene = ui::scene([&](ManagedScene &owner) {
    model = take(owner.state(std::string("12-34")));
    return ui::maskedInput(code, "99-99", model);
  });

  scene.onError([&](const ManagedDiagnostic &) {
    ++reports;
    proxy.reset();
  });
  scene.configure([&](ManagedScene &) -> std::expected<void, ManagedError> {
    proxy = std::make_unique<ui::TextProperty>(code.text());
    take(model.set("wrong"));

    const auto operation = proxy->set("56-78");
    auto result = operation.result();

    if (!result) {
      returned = result.error();
    }

    return result;
  });

  const auto prepared = scene.prepareChecked();
  const auto diagnostics = take(scene.diagnostics());

  check(!prepared && !proxy && returned && returned->mask && returned->mask->code == MaskError::SOURCE_NOT_ACCEPTABLE &&
          returned->setupStopped && returned->operation == std::string_view("text.set") &&
          returned->operationOrigin.has_value() && reports == 1 && diagnostics.errors.size() == 1 &&
          diagnostics.errors.front().error.mask == returned->mask,
        "retired proxy returns the exact stamped setup error without a duplicate collector report");
}

void callbackAdmissionLifetime() {
  struct Callback {
    std::unique_ptr<ManagedScene> *owner;

    explicit operator bool() const {
      owner->reset();
      return true;
    }

    void operator()(const TextEditedEvent &) const {
    }

    void operator()(const EditingFinishedEvent &) const {
    }
  };

  for (bool finished : {false, true}) {
    auto app = take(Application::create());
    auto owner = take(ManagedScene::create(*app));
    ui::Ref<MaskedInput> code;
    take(ui::mount(*owner, ui::maskedInput(code, "99-99")));
    const Callback callback{&owner};
    auto registration =
      finished ? owner->onEditingFinished(code.node(), callback) : owner->onTextEdited(code.node(), callback);
    check(!owner && !registration && std::get<TreeError>(registration.error().cause) == TreeError::CLOSED,
          "callable bool may delete scene before registerEditing; admission returns CLOSED without dead owner access");
  }
}

void resourcesAndFailedRecipes() {
  ui::SceneResourceOptions options;
  options.format = ui::SceneResourceFormat::CONFIGURATION;
  auto scene = ui::scene(ui::resource("scene{MaskedInput#code{mask=\"AA-99\" text=\"AB-12\" width=17}}", options));
  take(scene.prepareChecked());
  auto typed = scene.get<MaskedInput>("code");
  auto base = scene.get<LineEdit>("code");
  check(take(typed.text().get()) == "AB-12" && take(base.text().get()) == "AB-12" &&
          typed.node().id() == base.node().id(),
        "resource has real MaskedInput identity and checked existing LineEdit base observation");
  {
    auto app = take(Application::create());
    auto owner = take(ManagedScene::create(*app));
    ui::Ref<MaskedInput> reference;
    ui::SceneResourceOptions alias;
    alias.format = ui::SceneResourceFormat::CONFIGURATION;
    take(alias.registry.add<MaskedInput>("Code", [=](ui::SceneResourceArguments) {
      return ui::maskedInput(reference, "AA-99", "AB-12").readOnly(true);
    }));
    take(ui::mount(*owner, ui::resource("scene{Code{text=\"CD-34\" readOnly=false}}", alias)));
    check(take(reference.text().get()) == "CD-34",
          "sparse custom alias merges actual preset pattern and supplied text");
    take(app->router().dispatch(PasteInputEvent{"X"}));
    check(take(reference.text().get()) == "CD-34X", "explicit false readOnly overrides the real custom factory preset");
  }
  for (const auto &resource : {std::string("scene{Code{text=\"bad\"}}"), std::string("scene{Code{mask=\"99-99\"}}")}) {
    auto app = take(Application::create());
    auto owner = take(ManagedScene::create(*app));
    ui::SceneResourceOptions alias;
    alias.format = ui::SceneResourceFormat::CONFIGURATION;
    take(alias.registry.add<MaskedInput>("Code", [](ui::SceneResourceArguments) {
      return ui::maskedInput("AA-99", "AB-12");
    }));
    auto failed = ui::mount(*owner, ui::resource(resource, alias));
    const auto path = resource.find("text") != std::string::npos ? ".text" : ".mask";
    const bool attributed = !failed && failed.error().mask &&
                            failed.error().mask->code == MaskError::SOURCE_NOT_ACCEPTABLE &&
                            failed.error().sceneResource && failed.error().sceneResource->propertyPath &&
                            failed.error().sceneResource->propertyPath->ends_with(path);
    if (!attributed && !failed) {
      std::cerr << "resource attribution: " << resource << '\n';
      ui::SceneReport report;
      report.failure = failed.error();
      ui::reportToStderr(report);
    }
    check(attributed,
          "relational rejection follows real sparse merge and retains the actually supplied causal resource leaf");
  }
  {
    auto app = take(Application::create());
    auto owner = take(ManagedScene::create(*app));
    auto model = take(owner->state(std::string("AB-12")));
    ui::SceneResourceOptions bound;
    bound.format = ui::SceneResourceFormat::CONFIGURATION;
    take(bound.registry.add<MaskedInput>("Bound", [=](ui::SceneResourceArguments) {
      return ui::maskedInput("AA-99", model);
    }));
    const auto before = take(model.snapshot());
    auto rejected = ui::mount(*owner, ui::resource("scene{Bound{text=\"AB-12\"}}", bound));
    check(!rejected && rejected.error().mask && rejected.error().mask->code == MaskError::INITIAL_CONFLICT &&
            take(model.snapshot()) == before && rejected.error().sceneResource &&
            rejected.error().sceneResource->propertyPath &&
            rejected.error().sceneResource->propertyPath->ends_with(".text"),
          "equal explicit text still conflicts with an external model and does not create a source revision");
  }
  {
    auto app = take(Application::create());
    auto owner = take(ManagedScene::create(*app));
    auto failed = ui::mount(*owner, ui::vbox(ui::hbox(ui::maskedInput(InputMask::compile("0")))));
    check(!failed && failed.error().mask && failed.error().mask->code == MaskError::UNSUPPORTED_TOKEN,
          "checked mask failure survives nested recipe erasure without native work");
  }

  {
    auto app = take(Application::create());
    auto owner = take(ManagedScene::create(*app));
    auto model = take(owner->state(std::string("AB-12")));
    ui::Ref<MaskedInput> reference;
    ui::SceneResourceOptions bound;

    bound.format = ui::SceneResourceFormat::CONFIGURATION;
    take(bound.registry.add<MaskedInput>("Bound", [=](ui::SceneResourceArguments) {
      return ui::maskedInput(reference, "AA-99", model);
    }));

    const std::string resource = "scene{Bound{mask=\"99-99\"}}";
    const auto before = take(model.snapshot());
    const auto rejected = ui::mount(*owner, ui::resource(resource, bound));

    check(!rejected && rejected.error().phase == ManagedPhase::BIND && rejected.error().mask &&
            rejected.error().mask->code == MaskError::SOURCE_NOT_ACCEPTABLE &&
            std::get<TreeError>(rejected.error().cause) == TreeError::INVALID_ARGUMENT &&
            rejected.error().sceneResource && rejected.error().sceneResource->propertyPath &&
            rejected.error().sceneResource->propertyPath->ends_with(".mask") &&
            rejected.error().sceneResource->offset == resource.find("mask") && take(model.snapshot()) == before &&
            reference.node() == Node<MaskedInput>{},
          "resource mask override retains its exact causal leaf without changing the external source or error");
  }
  {
    auto app = take(Application::create());
    auto owner = take(ManagedScene::create(*app));
    auto failed = ui::mount(*owner, ui::resource("scene{MaskedInput{mask=\"99-99\" displayMode=PASSWORD}}", options));
    check(!failed && failed.error().sceneResource && failed.error().sceneResource->propertyPath &&
            failed.error().sceneResource->propertyPath->ends_with(".displayMode"),
          "unsupported masked display mode preserves its actual resource leaf");
  }
}

class Executor final : public BackgroundExecutor {
public:
  std::vector<std::shared_ptr<BackgroundJob>> jobs;

  std::expected<BackgroundTicket, BackgroundError> submit(std::unique_ptr<BackgroundJob> &job) override {
    jobs.emplace_back(std::move(job));
    return BackgroundTicket(jobs.back());
  }

  void service() noexcept override {
  }

  std::uint64_t capacityEpoch() const noexcept override {
    return 0;
  }

  void finish(std::size_t index) {
    auto job = jobs.at(index);
    job->run(job->stopToken());
    take(job->publish());
  }
};

void realAsyncFieldComposition() {
  Executor executor;
  ui::Ref<MaskedInput> code;
  ui::Ref<FormField> field;
  Application *app{};
  ManagedScene *owner{};
  int synchronous{};
  auto scene = ui::scene(ui::formField("Code", ui::maskedInput(code, "99-99"),
                                       ui::FormFieldConfig{.validate =
                                                             [&](std::string_view) {
                                                               ++synchronous;
                                                               return FieldValidation::valid();
                                                             },
                                                           .validateAsync =
                                                             [](std::string_view, std::stop_token) {
                                                               return FieldValidation::valid();
                                                             }})
                           .reference(field),
                         {.application = {.backgroundExecutor = &executor}});
  scene.configure([&](ManagedScene &managed, Application &application) {
    owner = &managed;
    app = &application;
  });
  take(scene.prepareChecked());
  take(code.focus());
  const auto cycle = [&] {
    take(app->scheduler().dispatch());
    take(owner->afterDispatch(*app));
  };
  take(app->router().dispatch(PasteInputEvent{"12"}));
  cycle();
  check(synchronous == 0 && executor.jobs.empty() && take(code.committedText().snapshot()).bytes().empty(),
        "incomplete masked draft reaches neither synchronous field rule nor async worker");
  take(app->router().dispatch(PasteInputEvent{"34"}));
  cycle();
  check(synchronous == 1 && executor.jobs.size() == 1 && take(field.validation()).status == FieldStatus::PENDING,
        "complete mask uses the existing FormField rule and actual async admission pipeline");
  take(code.clear().result());
  cycle();
  executor.finish(0);
  cycle();
  check(take(code.committedText().snapshot()).bytes().empty() && executor.jobs.size() == 1 &&
          take(field.validation()).status == FieldStatus::UNCHECKED,
        "clear retires the pending intent; stale worker completion cannot publish an old valid mask value");
  take(app->router().dispatch(PasteInputEvent{"5678"}));
  cycle();
  check(executor.jobs.size() == 2, "new complete candidate admits its own async intent");
  executor.finish(1);
  cycle();
  check(take(code.committedText().snapshot()).bytes() == "56-78" &&
          take(field.validation()).status == FieldStatus::VALID,
        "current accepted async result publishes the exact formatted source through the existing gate");
  auto app2 = take(Application::create());
  auto owner2 = take(ManagedScene::create(*app2));
  auto rejected = ui::mount(*owner2, ui::formField("Code", ui::maskedInput("99-99"),
                                                   ui::FormFieldConfig{.editor = {.options = {.readOnly = true}}}));
  check(!rejected && std::get<TreeError>(rejected.error().cause) == TreeError::INVALID_ARGUMENT,
        "custom recipe rejects competing config.editor options explicitly");
  take(ui::mount(*owner2, ui::formField("Bare braces", ui::maskedInput("99-99"), {})));
}

void explicitFieldValidationShape() {
  ui::Ref<MaskedInput> code;
  ui::Ref<FormField> field;
  int checks{};
  Application *app{};
  auto scene = ui::scene(ui::formField("Code", ui::maskedInput(code, "99-99"),
                                       ui::FormFieldConfig{.validate =
                                                             [&](std::string_view) {
                                                               ++checks;
                                                               return FieldValidation::valid();
                                                             }})
                           .reference(field));
  scene.configure([&](ManagedScene &, Application &application) {
    app = &application;
  });
  take(scene.prepareChecked());
  take(code.focus());
  const auto unset = field.validate();
  check(unset && !*unset && checks == 0, "explicit field validation rejects unset mask before semantic rule");
  checks = 0;
  take(app->router().dispatch(PasteInputEvent{"1"}));
  const auto partial = field.validate();
  check(partial && !*partial && checks == 0, "explicit field validation rejects partial mask before semantic rule");
  checks = 0;
  take(app->router().dispatch(PasteInputEvent{"234"}));
  check(take(field.validate()) && checks == 2,
        "complete draft uses the semantic rule at publication and explicit check");
  take(code.clear().result());
  checks = 0;
  take(app->router().dispatch(PasteInputEvent{"x"}));
  const auto wrong = field.validate();
  check(wrong && !*wrong && checks == 0, "explicit field validation rejects wrong shape before semantic rule");
}

void clipboardAndLiteralData() {
  struct MemoryClipboard : Clipboard {
    std::string bytes;
    bool fail{};

    std::expected<std::string, TreeError> read(std::size_t) override {
      return bytes;
    }

    std::expected<void, TreeError> write(std::string_view value) override {
      if (fail) {
        return std::unexpected(TreeError::CLOSED);
      }
      bytes = value;
      return {};
    }
  };

  auto clipboard = std::make_shared<MemoryClipboard>();
  Fixture fixture("12-34", EditMode::IMMEDIATE, false, "99-99", {4096, 4096, 4096, 8192}, clipboard);
  fixture.command(Action::MOVE_HOME);
  fixture.command(Action::MOVE_RIGHT);
  fixture.command(Action::MOVE_RIGHT);
  fixture.command(Action::MOVE_RIGHT, true);
  take(fixture.router->dispatch(KeyEvent{InputKey::CHARACTER, U'c', {.control = true}}));
  check(clipboard->bytes == "-", "copy includes the actual selected literal bytes");
  clipboard->fail = true;
  take(fixture.router->dispatch(KeyEvent{InputKey::CHARACTER, U'x', {.control = true}}));
  check(fixture.draft() == "12-34" && !fixture.binding->canUndo(),
        "failed clipboard write leaves draft and history intact");
  clipboard->fail = false;
  take(fixture.router->dispatch(KeyEvent{InputKey::CHARACTER, U'x', {.control = true}}));
  check(fixture.draft() == "1234" && take(fixture.model->snapshot())->value == "12-34",
        "cut removes the selected literal once without publishing the incomplete draft");
  take(fixture.binding->undo());
  check(fixture.draft() == "12-34", "one undo restores the cut literal and exact selection");
  clipboard->bytes = "5678";
  take(fixture.router->dispatch(KeyEvent{InputKey::CHARACTER, U'a', {.control = true}}));
  take(fixture.router->dispatch(KeyEvent{InputKey::CHARACTER, U'v', {.control = true}}));
  check(fixture.draft() == "56-78" && take(fixture.model->snapshot())->value == "56-78",
        "clipboard paste uses the same one-step literal preparation and publication");
  Fixture literalData({}, EditMode::IMMEDIATE, false, "9-X");
  literalData.paste("1");
  take(literalData.router->dispatch(TextInputEvent{U'-'}));
  check(literalData.draft() == "1--" && take(literalData.model->snapshot())->value == "1--",
        "a separator-shaped character remains real data when the next X slot admits it");
  Fixture navigation("12-34");
  navigation.command(Action::MOVE_HOME);
  navigation.command(Action::MOVE_RIGHT);
  navigation.command(Action::MOVE_RIGHT);
  take(navigation.router->dispatch(TextInputEvent{U'-'}));
  take(navigation.tree->read(navigation.node, [&](const MaskedInput &edit) {
    check(edit.cursor() == 3 && edit.anchor() == 3,
          "typing the literal under the caret navigates over that real grapheme");
  }));
  check(navigation.draft() == "12-34" && !navigation.binding->canUndo(),
        "literal navigation does not fabricate a text history operation");
}

void movedMasksRemainValues() {
  auto original = take(InputMask::compile("9"));
  auto moved = std::move(original);
  const auto digit = take(GraphemeText::from("1"));

  check(original.pattern() == "9" && moved.pattern() == "9" && original.check(digit) && moved.check(digit),
        "move construction leaves both immutable mask values usable");

  auto assigned = take(InputMask::compile("A"));

  assigned = std::move(moved);
  check(moved.pattern() == "9" && assigned.pattern() == "9" && moved.check(digit) && assigned.check(digit),
        "move assignment preserves the source's immutable owner");

  auto *same = &assigned;

  assigned = std::move(*same);
  check(assigned.pattern() == "9" && assigned.check(digit), "self-move retains a usable immutable mask value");

  auto app = take(Application::create());
  auto owner = take(ManagedScene::create(*app));

  take(ui::mount(*owner, ui::vbox(ui::maskedInput(original, "1"), ui::maskedInput(moved, "2"),
                                  ui::maskedInput(std::move(assigned), "3"))));
  check(assigned.pattern() == "9" && assigned.check(digit), "recipe transfer retains the supplied mask value");
}
} // namespace

int main() {
  compilationAndUnicode();
  preparedEdits();
  nativePasteAndHistory();
  multiLiteralTyping();
  scalarCompositionAcrossLiterals();
  draftModesAndSources();
  deletionUnicodeAndAtomicFailure();
  validationRetiresCustomEditor();
  callbackRetirementAndManagedObservation();
  proxyRetirementDuringMutation();
  resultRetirementDuringResolve();
  retiredProxyCollectorReceipt();
  callbackAdmissionLifetime();
  resourcesAndFailedRecipes();
  realAsyncFieldComposition();
  explicitFieldValidationShape();
  clipboardAndLiteralData();
  movedMasksRemainValues();
  std::cout << "Masked input failures: " << failures << '\n';
  return failures ? 1 : 0;
}

// Copyright (c) 2027 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/layout.hpp>
#include <portals/range_slider.hpp>

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <optional>
#include <vector>

namespace {
using namespace portals;
int failures{};

void check(bool condition, const char *description) {
  if (!condition) {
    ++failures;
    std::cerr << description << '\n';
  }
}

template <class T, class E> T take(std::expected<T, E> result) {
  if (!result) {
    std::cerr << "fixture setup or operation failed\n";
    std::exit(2);
  }

  if constexpr (!std::is_void_v<T>) {
    return std::move(*result);
  }
}

struct Fixture {
  std::unique_ptr<Scheduler> scheduler = take(Scheduler::create());
  std::unique_ptr<WidgetTree> tree = take(WidgetTree::create(*scheduler));
  Node<Widget> root = take(tree->root());
  Node<RangeSlider> node = take(tree->emplace<RangeSlider>(root));
  std::unique_ptr<EventRouter> router = take(EventRouter::create(*tree));
  std::shared_ptr<Property<NumericInterval>> model =
    take(Property<NumericInterval>::create(*tree, node, take(NumericInterval::create(20, 80)), Invalidation::PAINT));
  std::optional<RangeSliderBinding> binding;

  Fixture() {
    take(router->setPointerCaptureCapabilities({true, true, true}));
    binding.emplace(take(bindRangeSlider(*tree, *router, node, model)));
    take(router->setFocus(node));
    const auto viewport = take(CellRect::from({}, {11, 1}));
    take(tree->frame([&] {
      take(layoutTree(*tree, root, viewport, viewport));
    }));
  }

  NumericInterval value() {
    return take(model->snapshot())->value;
  }

  void action(Action value) {
    take(router->invoke(node, ActionEvent{value}));
  }

  void mouse(int column, MouseAction action) {
    take(router->dispatch(MouseInputEvent{column, 0, MouseButton::LEFT, action}));
  }
};

void keyboard() {
  Fixture f;
  f.action(Action::MOVE_RIGHT);
  check(f.value().lower() == 21 && f.value().upper() == 80, "right moves the lower endpoint");
  f.action(Action::ACTIVATE);
  f.action(Action::MOVE_LEFT);
  check(f.value().lower() == 21 && f.value().upper() == 79, "activate selects the upper endpoint");
  f.action(Action::MOVE_HOME);
  check(f.value().lower() == 21 && f.value().upper() == 21, "upper endpoint cannot cross lower");
  f.action(Action::MOVE_RIGHT);
  check(f.value().upper() == 22, "coincident endpoints can be separated");
  f.action(Action::ACTIVATE);
  f.action(Action::MOVE_END);
  check(f.value().lower() == 22 && f.value().upper() == 22, "lower endpoint cannot cross upper");
}

struct Capture : PaintContext {
  std::vector<std::string> glyphs;

  std::expected<void, TreeError> submit(std::span<const RenderCommand> commands) override {
    for (const auto &command : commands) {
      if (const auto *text = std::get_if<TextCommand>(&command)) {
        glyphs.emplace_back(text->text.bytes());
      }
    }

    return {};
  }
};

void paintBounds() {
  RangeSlider slider;
  take(slider.arrange(take(CellRect::from({}, {1, 1}))));
  Capture one;
  take(slider.paint(one));
  check(one.glyphs.size() == 1, "one-cell track paints one visible active handle");
  take(slider.arrange(take(CellRect::from({}, {0, 1}))));
  Capture empty;
  take(slider.paint(empty));
  check(empty.glyphs.empty(), "zero-width track emits no text");
}

void sharedHandlePaint() {
  Fixture f;
  const auto paint = [&] {
    Capture capture;
    take(f.tree->frame([&] {
      take(f.tree->paint(f.node, capture));
    }));

    return capture.glyphs;
  };
  const auto shows = [](const auto &glyphs, std::string_view value) {
    return std::ranges::find(glyphs, value) != glyphs.end();
  };

  const auto point = take(NumericInterval::create(65, 65));
  take(f.model->set(point));
  take(f.binding->sync());
  auto glyphs = paint();
  check(shows(glyphs, "\xc2\xab") && !shows(glyphs, "[") && !shows(glyphs, "]"),
        "coincident handles use a shared lower marker instead of a lone bracket");

  f.action(Action::ACTIVATE);
  glyphs = paint();
  check(shows(glyphs, "\xc2\xbb") && f.value() == point, "switching the shared marker does not edit the interval");

  const auto rounded = take(NumericInterval::create(62, 64));
  take(f.model->set(rounded));
  take(f.binding->sync());
  glyphs = paint();
  check(shows(glyphs, "\xc2\xbb") && f.value() == rounded, "different endpoints can share one rounded cell");

  f.action(Action::MOVE_END);
  glyphs = paint();
  check(shows(glyphs, "[") && shows(glyphs, "]") && !shows(glyphs, "\xc2\xbb"),
        "separating the handles restores both ordinary markers");
}

void pointer() {
  Fixture f;
  f.mouse(2, MouseAction::PRESS);
  f.mouse(6, MouseAction::MOVE);
  f.mouse(7, MouseAction::RELEASE);
  check(f.value().lower() == 70 && f.value().upper() == 80, "captured lower drag applies final release");
  f.mouse(8, MouseAction::PRESS);
  f.mouse(3, MouseAction::MOVE);
  f.mouse(3, MouseAction::RELEASE);
  check(f.value().lower() == 70 && f.value().upper() == 70, "upper drag stops at lower endpoint");
}

void exactHandlePress() {
  Fixture f;
  take(f.model->set(take(NumericInterval::create(22, 78))));
  take(f.binding->sync());
  f.mouse(2, MouseAction::PRESS);
  f.mouse(2, MouseAction::RELEASE);
  check(f.value().lower() == 22 && f.value().upper() == 78,
        "press and release on a rounded handle preserve the off-grid values");
}

void cancelledCapture() {
  Fixture f;
  f.mouse(2, MouseAction::PRESS);
  take(f.router->cancelPointerCapture());
  f.mouse(8, MouseAction::PRESS);
  f.mouse(9, MouseAction::MOVE);
  f.mouse(9, MouseAction::RELEASE);
  check(f.value().lower() == 20 && f.value().upper() == 90,
        "a new press can grab the other handle after host cancellation");
}

void refreshAfterFocusRecovery() {
  Fixture f;
  const auto other = take(f.tree->emplace<Label>(f.root, take(GraphemeText::from("Other"))));
  auto changed = take(NumericInterval::create(35, 65));
  bool lostFocus{};
  auto otherBinding = take(f.router->bind(
    other,
    [](Label &, const RoutedEvent &) {
      return EventReply::IGNORED;
    },
    [&](Label &, bool focused) -> std::expected<void, TreeError> {
      if (!focused) {
        take(f.model->set(changed));
        lostFocus = true;
      }

      return {};
    }));
  take(f.router->setFocus(other));
  take(f.tree->setEnabled(other, false));
  take(f.binding->sync());
  NumericInterval shown;
  take(f.tree->read(f.node, [&](const RangeSlider &slider) {
    shown = slider.value();
  }));
  check(lostFocus && shown == changed, "focus recovery must publish the property revision written by focus loss");
}

void sourceConflict() {
  Fixture f;
  f.mouse(2, MouseAction::PRESS);
  take(f.model->set(take(NumericInterval::create(30, 60))));
  f.mouse(9, MouseAction::MOVE);
  f.mouse(9, MouseAction::RELEASE);
  check(f.value().lower() == 30 && f.value().upper() == 60, "external revision wins over a stale drag");
}
} // namespace

int main() {
  keyboard();
  paintBounds();
  sharedHandlePaint();
  pointer();
  exactHandlePress();
  sourceConflict();
  refreshAfterFocusRecovery();
  cancelledCapture();
  std::cout << "Range slider failures: " << failures << '\n';
  return failures ? 1 : 0;
}

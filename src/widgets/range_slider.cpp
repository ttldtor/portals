// Copyright (c) 2027 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include "action_state.hpp"
#include <portals/managed.hpp>
#include <portals/range_slider.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace portals {
namespace {
GraphemeText glyph(std::string_view text, std::string_view fallback, WidthPolicy width) {
  auto value = GraphemeText::from(text, width);

  if (value && value->measure() == 1) {
    return std::move(*value);
  }

  return GraphemeText::from(fallback, width).value();
}

std::int32_t thumbColumn(double value, NumericRange range, std::int32_t width) noexcept {
  const auto fraction = (value - range.minimum) / (range.maximum - range.minimum);

  return width > 1 ? static_cast<std::int32_t>(std::round(fraction * static_cast<double>(width - 1))) : 0;
}

IntervalThumb nearestThumb(NumericInterval value, std::int32_t width, std::int64_t column,
                           IntervalThumb active) noexcept {
  const auto lower = thumbColumn(value.lower(), value.range(), width);
  const auto upper = thumbColumn(value.upper(), value.range(), width);

  if (column < lower) {
    return IntervalThumb::LOWER;
  }

  if (column > upper) {
    return IntervalThumb::UPPER;
  }

  const auto left = column - lower;
  const auto right = upper - column;

  if (left == right) {
    return active;
  }

  return left < right ? IntervalThumb::LOWER : IntervalThumb::UPPER;
}

struct PointerPosition {
  std::int32_t width;
  std::int64_t column;

  double candidate(NumericRange range) const noexcept {
    const auto fraction = std::clamp(static_cast<double>(column) / static_cast<double>(width - 1), 0.0, 1.0);

    return std::lerp(range.minimum, range.maximum, fraction);
  }
};
} // namespace

RangeSlider::RangeSlider(WidthPolicy width, RangeSliderOptions options, ControlStyle style, SizePolicy policy)
    : Control(GraphemeText::from("", width).value(), "", "", style, policy), options_(options),
      track_(glyph("\xe2\x94\x80", "-", width)), fill_(glyph("\xe2\x94\x81", "=", width)),
      lower_(glyph("[", "[", width)), upper_(glyph("]", "]", width)), sharedLower_(glyph("\xc2\xab", "<", width)),
      sharedUpper_(glyph("\xc2\xbb", ">", width)) {
}

std::expected<CellSize, TreeError> RangeSlider::measure(CellSize) {
  if (options_.preferredWidth < 0 || options_.maxPaintCells == 0) {
    return std::unexpected(TreeError::INVALID_ARGUMENT);
  }

  return CellSize{options_.preferredWidth, 1};
}

std::expected<void, TreeError> RangeSlider::arrange(CellRect local) {
  auto bounds = CellRect::from({}, local.size());

  if (!bounds) {
    return std::unexpected(TreeError::INVALID_GEOMETRY);
  }

  bounds_ = *bounds;

  return {};
}

std::expected<void, TreeError> RangeSlider::paint(PaintContext &context) {
  auto measured = measure({});

  if (!measured) {
    return std::unexpected(measured.error());
  }

  const auto size = bounds_.size();

  if (bounds_.empty()) {
    return {};
  }

  if (static_cast<std::uint64_t>(size.width) * static_cast<std::uint64_t>(size.height) > options_.maxPaintCells) {
    return std::unexpected(TreeError::WOULD_BLOCK);
  }

  std::optional<ComputedStyle> manual;

  if (!computedStyle()) {
    manual.emplace(Control::styleDefaults());
  }

  const auto style = computedStyle() ? detail::ComputedStyleView(*computedStyle()) : detail::ComputedStyleView(*manual);
  const auto ink = !enabled() ? style.disabled : focused() ? style.focused : style.normal;
  const std::array<RenderCommand, 1> background{FillCommand{bounds_, bounds_, ink}};
  auto painted = context.submit(background);

  if (!painted) {
    return painted;
  }

  const auto state = !enabled() ? 2 : focused() ? 1 : 0;
  const auto parts = style.sliderParts ? (*style.sliderParts)[state] : SliderAppearance{ink, ink, ink};
  const auto lower = thumbColumn(value_.lower(), value_.range(), size.width);
  const auto upper = thumbColumn(value_.upper(), value_.range(), size.width);
  const bool sharedCell = lower == upper;
  const auto &lowerGlyph = sharedCell ? sharedLower_ : lower_;
  const auto &upperGlyph = sharedCell ? sharedUpper_ : upper_;

  for (std::int32_t column = 0; column < size.width; ++column) {
    const bool isLower = column == lower && (!sharedCell || active_ == IntervalThumb::LOWER);
    const bool isUpper = column == upper && (!sharedCell || active_ == IntervalThumb::UPPER);
    const bool selected = (isLower && active_ == IntervalThumb::LOWER) || (isUpper && active_ == IntervalThumb::UPPER);
    const bool filled = column > lower && column < upper;
    const auto &symbol = isLower ? lowerGlyph : isUpper ? upperGlyph : filled ? fill_ : track_;
    auto partInk = selected ? parts.thumb : filled ? parts.fill : parts.track;

    if (selected && focused() && enabled()) {
      partInk.bold = true;
      partInk.underline = true;
    }

    const std::array<RenderCommand, 1> command{TextCommand{{column, 0}, symbol, bounds_, partInk}};
    painted = context.submit(command);

    if (!painted) {
      return painted;
    }
  }

  return {};
}

struct RangeSliderBinding::State final : ui::detail::SceneActivity {
  struct Drag {
    PointerCapture capture;
    std::uint64_t revision;
    std::optional<std::int32_t> pressedHandleColumn;
  };

  WidgetTree &tree;
  EventRouter &router;
  Node<RangeSlider> node;
  std::shared_ptr<Property<NumericInterval>> model;
  std::optional<Drag> drag;
  bool retired{};

  State(WidgetTree &source, EventRouter &events, Node<RangeSlider> target,
        std::shared_ptr<Property<NumericInterval>> property)
      : tree(source), router(events), node(target), model(std::move(property)) {
  }

  bool active() const noexcept override {
    return !retired;
  }

  void service() noexcept override {
  }

  bool requiresPointerMotion() const noexcept override {
    return true;
  }

  void cancel() noexcept override {
    retired = true;
    drag.reset();
  }

  std::expected<void, TreeError> display(RangeSlider &slider, NumericInterval value, IntervalThumb active) {
    if (value == slider.value_ && active == slider.active_) {
      return {};
    }

    auto invalidated = tree.invalidate(node, Invalidation::PAINT);

    if (!invalidated) {
      return invalidated;
    }

    slider.value_ = value;
    slider.active_ = active;

    return {};
  }

  std::expected<void, TreeError> sync() {
    if (retired) {
      return {};
    }

    // Focus recovery can call user code that changes the property or retires this binding.
    auto focus = router.focused();

    if (!focus) {
      return std::unexpected(focus.error());
    }

    if (retired) {
      return {};
    }

    const auto snapshot = model->snapshot();

    if (!snapshot) {
      return std::unexpected(snapshot.error());
    }

    if (drag && drag->revision != (*snapshot)->revision) {
      drag.reset();
    }

    auto styled = syncControl(tree, node, *focus);

    if (!styled) {
      return styled;
    }

    std::expected<void, TreeError> result;
    auto edited = tree.edit(node, [&](RangeSlider &slider) {
      result = display(slider, (*snapshot)->value, slider.active_);
    });

    return edited ? result : edited;
  }

  std::expected<PointerPosition, TreeError> pointerPosition(const MouseInputEvent &mouse) const {
    auto info = tree.inspect(node);

    if (!info) {
      return std::unexpected(info.error());
    }

    if (!info->geometry.valid) {
      return PointerPosition{};
    }

    const auto &surface = info->geometry.surface;

    return PointerPosition{surface.size().width, static_cast<std::int64_t>(mouse.column) - surface.origin().x};
  }

  std::expected<EventReply, TreeError>
  commit(RangeSlider &slider, std::expected<NumericInterval, NumericError> candidate, IntervalThumb active) {
    if (!candidate) {
      return std::unexpected(TreeError::INVALID_ARGUMENT);
    }

    auto receipt = model->set(*candidate);

    if (!receipt) {
      return std::unexpected(receipt.error());
    }

    if (drag) {
      drag->revision = receipt->snapshot->revision;
    }

    return display(slider, receipt->snapshot->value, active).transform([] {
      return EventReply::HANDLED;
    });
  }

  std::expected<EventReply, TreeError> press(RangeSlider &slider, const MouseInputEvent &mouse,
                                             const PropertyChange<NumericInterval> &snapshot,
                                             PointerPosition position) {
    if (position.width < 2) {
      return EventReply::HANDLED;
    }

    auto capture = router.capturePointer(node);

    if (!capture && capture.error() != TreeError::INVALID_ARGUMENT) {
      return std::unexpected(capture.error());
    }

    const auto &value = snapshot.value;
    const auto active = nearestThumb(value, position.width, position.column, slider.active_);
    const auto endpoint = active == IntervalThumb::LOWER ? value.lower() : value.upper();
    const bool onHandle = position.column == thumbColumn(endpoint, value.range(), position.width);

    if (capture) {
      drag.emplace(Drag{std::move(*capture), snapshot.revision,
                        onHandle ? std::optional<std::int32_t>{mouse.column} : std::nullopt});
    }

    auto applied = onHandle ? display(slider, value, active).transform([] {
      return EventReply::HANDLED;
    })
                            : commit(slider, value.moved(active, position.candidate(value.range())), active);

    if (!applied) {
      drag.reset();
    }

    return applied;
  }

  std::expected<EventReply, TreeError> pointer(RangeSlider &slider, const MouseInputEvent &mouse,
                                               const PropertyChange<NumericInterval> &snapshot) {
    const bool pressLeft =
      mouse.action == MouseAction::PRESS && mouse.button == MouseButton::LEFT && mouse.modifiers == InputModifiers{};
    const bool releaseLeft = mouse.action == MouseAction::RELEASE && mouse.button == MouseButton::LEFT;
    const bool continuing = drag && (mouse.action == MouseAction::MOVE || releaseLeft);

    if (!pressLeft && !continuing) {
      return EventReply::IGNORED;
    }

    auto position = pointerPosition(mouse);

    if (!position) {
      return std::unexpected(position.error());
    }

    if (pressLeft) {
      if (drag && !drag->capture.connected()) {
        drag.reset();
      }

      return drag ? std::expected<EventReply, TreeError>{EventReply::HANDLED}
                  : press(slider, mouse, snapshot, *position);
    }

    // The router detaches capture immediately before delivering its matching release.
    if (!drag->capture.connected() && !(releaseLeft && detail::PointerCaptureAccess::released(drag->capture))) {
      drag.reset();

      return EventReply::IGNORED;
    }

    const auto &value = snapshot.value;
    const auto active = slider.active_;
    std::expected<EventReply, TreeError> result{EventReply::HANDLED};

    // Grabbing the rounded terminal cell must not round an exact model value in place.
    if (position->width > 1 && drag->pressedHandleColumn != mouse.column) {
      drag->pressedHandleColumn.reset();
      result = commit(slider, value.moved(active, position->candidate(value.range())), active);
    }

    if (releaseLeft || !result) {
      drag.reset();
    }

    return result;
  }

  std::expected<EventReply, TreeError> keyboard(RangeSlider &slider, const RoutedEvent &event, NumericInterval value) {
    const auto *action = std::get_if<ActionEvent>(&event);
    const auto *key = std::get_if<KeyEvent>(&event);
    const auto *text = std::get_if<TextInputEvent>(&event);
    const bool plainAction = action && action->modifiers == InputModifiers{} && action->keyAction != KeyAction::RELEASE;
    const bool plainKey = key && key->modifiers == InputModifiers{} && key->action != KeyAction::RELEASE;
    const bool space =
      (text && text->modifiers == InputModifiers{} && text->scalar == U' ') ||
      (plainKey && key->action == KeyAction::PRESS && key->key == InputKey::CHARACTER && key->scalar == U' ');
    const auto active = slider.active_;

    if (space || (plainAction && action->action == Action::ACTIVATE && action->keyAction == KeyAction::PRESS)) {
      drag.reset();
      const auto other = active == IntervalThumb::LOWER ? IntervalThumb::UPPER : IntervalThumb::LOWER;

      return display(slider, value, other).transform([] {
        return EventReply::HANDLED;
      });
    }

    if (plainAction && action->action == Action::CANCEL && drag) {
      drag.reset();

      return EventReply::HANDLED;
    }

    if (plainKey && (key->key == InputKey::PAGE_UP || key->key == InputKey::PAGE_DOWN)) {
      drag.reset();
      constexpr std::uint64_t PAGE_STEPS = 10;

      return commit(slider, value.stepped(active, key->key == InputKey::PAGE_UP ? 1 : -1, PAGE_STEPS), active);
    }

    if (!plainAction) {
      return EventReply::IGNORED;
    }

    switch (action->action) {
    case Action::MOVE_LEFT:
    case Action::MOVE_DOWN:
      drag.reset();
      return commit(slider, value.stepped(active, -1), active);
    case Action::MOVE_RIGHT:
    case Action::MOVE_UP:
      drag.reset();
      return commit(slider, value.stepped(active, 1), active);
    case Action::MOVE_HOME:
    case Action::MOVE_END:
      drag.reset();
      return commit(
        slider,
        value.moved(active, action->action == Action::MOVE_HOME ? value.range().minimum : value.range().maximum),
        active);
    default:
      return EventReply::IGNORED;
    }
  }

  std::expected<EventReply, TreeError> input(RangeSlider &slider, const RoutedEvent &event) {
    if (retired) {
      return EventReply::IGNORED;
    }

    const auto snapshot = model->snapshot();

    if (!snapshot) {
      return std::unexpected(snapshot.error());
    }

    if (drag && drag->revision != (*snapshot)->revision) {
      drag.reset();
    }

    if (const auto *mouse = std::get_if<MouseInputEvent>(&event)) {
      return pointer(slider, *mouse, **snapshot);
    }

    return keyboard(slider, event, (*snapshot)->value);
  }
};

RangeSliderBinding::RangeSliderBinding(std::shared_ptr<State> state, ActionBinding input,
                                       Subscription observation) noexcept
    : state_(std::move(state)), input_(std::move(input)), observation_(std::move(observation)) {
}

RangeSliderBinding::~RangeSliderBinding() {
  if (state_) {
    state_->cancel();
  }
}

RangeSliderBinding::RangeSliderBinding(RangeSliderBinding &&other) noexcept = default;

RangeSliderBinding &RangeSliderBinding::operator=(RangeSliderBinding &&other) noexcept {
  if (this != &other) {
    RangeSliderBinding retired(std::move(other));

    state_.swap(retired.state_);
    std::swap(input_, retired.input_);
    std::swap(observation_, retired.observation_);
  }

  return *this;
}

std::expected<void, TreeError> RangeSliderBinding::sync() {
  auto state = state_;

  return state ? state->sync() : std::unexpected(TreeError::INVALID_ARGUMENT);
}

std::expected<RangeSliderBinding, TreeError> bindRangeSlider(WidgetTree &tree, EventRouter &router,
                                                             Node<RangeSlider> node,
                                                             std::shared_ptr<Property<NumericInterval>> model) {
  if (!model) {
    return std::unexpected(TreeError::INVALID_ARGUMENT);
  }

  try {
    auto state = std::make_shared<RangeSliderBinding::State>(tree, router, node, std::move(model));
    auto observation = state->model->observe(node, [state](RangeSlider &, auto) {
      if (!state->retired) {
        auto synced = state->sync();

        if (!synced) {
          throw synced.error();
        }
      }
    });

    if (!observation) {
      return std::unexpected(observation.error());
    }

    auto input = router.bind(
      node,
      [state](RangeSlider &slider, const RoutedEvent &event) {
        auto result = state->input(slider, event);

        if (!result) {
          throw result.error();
        }

        return *result;
      },
      [state](RangeSlider &, bool focused) {
        if (!focused) {
          state->drag.reset();
        }

        return syncControl(state->tree, state->node, focused ? Node<Widget>{state->node} : Node<Widget>{});
      });

    if (!input) {
      return std::unexpected(input.error());
    }

    auto synced = state->sync();

    if (!synced) {
      return std::unexpected(synced.error());
    }

    return RangeSliderBinding(std::move(state), std::move(*input), std::move(*observation));
  } catch (const std::bad_alloc &) {
    return std::unexpected(TreeError::NO_MEMORY);
  }
}

std::expected<RangeSliderBinding, ManagedError>
ManagedScene::bindRangeSlider(Node<RangeSlider> node, std::shared_ptr<Property<NumericInterval>> model) {
  auto allowed = boundary(ManagedPhase::BIND, node);

  if (!allowed) {
    return std::unexpected(allowed.error());
  }

  auto inside = app_.tree().contains(root_, node);

  if (!inside || !*inside) {
    return std::unexpected(error(ManagedPhase::BIND, node, inside ? TreeError::INVALID_ARGUMENT : inside.error()));
  }

  auto binding = portals::bindRangeSlider(app_.tree(), app_.router(), node, std::move(model));

  if (!binding) {
    return std::unexpected(error(ManagedPhase::BIND, node, binding.error()));
  }

  auto admitted = admitActivity(binding->state_);

  if (!admitted) {
    return std::unexpected(admitted.error());
  }

  return std::move(*binding);
}
} // namespace portals

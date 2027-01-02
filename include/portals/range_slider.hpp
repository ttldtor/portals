// Copyright (c) 2027 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#pragma once

#include <portals/controls.hpp>
#include <portals/numeric_interval.hpp>

namespace portals {

/** @brief Intrinsic size and work bound for a one-row range slider. */
struct RangeSliderOptions {
  std::int32_t preferredWidth{20};  ///< Nonnegative intrinsic width in terminal cells.
  std::size_t maxPaintCells{16384}; ///< Positive bound on the painted area, including extra rows.
};

/** @brief Two handles on one horizontal track, backed by an owning ordered interval.
 * Paint uses only the last synchronized snapshot and highlights the active handle when focused.
 */
class RangeSlider final : public Control {
public:
  /** @brief Prepare single-cell glyphs and own the supplied configuration.
   * @param width Receiving terminal width policy. Incompatible line glyphs fall back to ASCII.
   * @param options Intrinsic width and paint limit.
   * @param style Manual appearance beneath theme rules.
   * @param policy Layout constraints validated by the layout owner.
   */
  explicit RangeSlider(WidthPolicy width = {}, RangeSliderOptions options = {}, ControlStyle style = {},
                       SizePolicy policy = DEFAULT_CONTENT_POLICY);

  /** @brief Report the intrinsic one-row extent.
   * @param available Offered extent. This control uses its intrinsic width.
   * @return Intrinsic extent or INVALID_ARGUMENT for invalid options.
   */
  std::expected<CellSize, TreeError> measure(CellSize available) override;

  /** @brief Retain the supplied extent in widget-local coordinates.
   * @param local Parent-local allocation.
   * @return Success or INVALID_GEOMETRY.
   */
  std::expected<void, TreeError> arrange(CellRect local) override;

  /** @brief Paint the track, selected interval and visible handles.
   * When both handles project to one cell, a shared marker identifies the active endpoint.
   * @param context Borrowed synchronous paint sink.
   * @return Success, WOULD_BLOCK above the configured cap, or the first validation or sink error.
   */
  std::expected<void, TreeError> paint(PaintContext &context) override;

  /** @return An owning copy of the last synchronized interval. */
  NumericInterval value() const noexcept {
    return value_;
  }

  /** @return The handle used by the next keyboard edit. */
  IntervalThumb activeThumb() const noexcept {
    return active_;
  }

private:
  friend class RangeSliderBinding;
  RangeSliderOptions options_;
  NumericInterval value_;
  IntervalThumb active_{IntervalThumb::LOWER};
  CellRect bounds_;
  GraphemeText track_;
  GraphemeText fill_;
  GraphemeText lower_;
  GraphemeText upper_;
  GraphemeText sharedLower_;
  GraphemeText sharedUpper_;
};

/** @brief UI-affine scope owning input and model observation for one range slider.
 * Tree and router must outlive the binding. Destruction disconnects any active pointer capture.
 */
class RangeSliderBinding {
public:
  /** @brief Detach later input and observation on the owner thread. */
  ~RangeSliderBinding();
  /** @brief Transfer uninterrupted ownership of the binding.
   * @param other Scope left empty after moving.
   */
  RangeSliderBinding(RangeSliderBinding &&other) noexcept;
  /** @brief Transfer ownership and retire the old binding.
   * @param other Scope left empty after moving.
   * @return This scope.
   */
  RangeSliderBinding &operator=(RangeSliderBinding &&other) noexcept;
  RangeSliderBinding(const RangeSliderBinding &) = delete;
  RangeSliderBinding &operator=(const RangeSliderBinding &) = delete;

  /** @brief Synchronize immediately on the UI thread after an external property write.
   * @return Success or a checked property or tree error. An empty scope returns INVALID_ARGUMENT.
   */
  std::expected<void, TreeError> sync();

private:
  friend class ManagedScene;
  friend std::expected<RangeSliderBinding, TreeError> bindRangeSlider(WidgetTree &, EventRouter &, Node<RangeSlider>,
                                                                      std::shared_ptr<Property<NumericInterval>>);
  struct State;
  RangeSliderBinding(std::shared_ptr<State> state, ActionBinding input, Subscription observation) noexcept;
  std::shared_ptr<State> state_;
  ActionBinding input_;
  Subscription observation_;
};

/** @brief Bind keyboard and pointer input to a single ordered property.
 * Tab remains form navigation. Space or Activate switches handles. An external revision ends an active drag.
 * The host must supply held-button motion and matching releases. Managed native scenes use
 * ManagedScene::bindRangeSlider to request that protocol at startup.
 * @param tree Borrowed UI tree.
 * @param router Borrowed router for the same tree.
 * @param node Live range slider.
 * @param model Non-null property in the same tree, retained until the binding is detached.
 * @return Owning binding scope or a checked tree, property or allocation error.
 */
std::expected<RangeSliderBinding, TreeError> bindRangeSlider(WidgetTree &tree, EventRouter &router,
                                                             Node<RangeSlider> node,
                                                             std::shared_ptr<Property<NumericInterval>> model);
} // namespace portals

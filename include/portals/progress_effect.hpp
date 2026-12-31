// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#pragma once

#include <portals/primitives.hpp>
#include <portals/progress.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>

namespace portals {
/** @brief Family-qualified native progress artwork; all variants accept an explicit deterministic frame. */
enum class ProgressEffectPreset {
  LOADING_SMOOTH,  ///< LoadingState.smooth.
  LOADING_FADE,    ///< LoadingState.fade.
  LOADING_WATER,   ///< LoadingState.water.
  LOADING_BRICKS,  ///< LoadingState.bricks.
  LOADING_SNAKE,   ///< LoadingState.snake.
  LOADING_TRAIN,   ///< LoadingState.train.
  LOADING_DOMINO,  ///< LoadingState.domino.
  LOADING_ZIP,     ///< LoadingState.zip.
  LOADING_MOW,     ///< LoadingState.mow.
  LOADING_LIGHTS,  ///< LoadingState.lights.
  LOADING_FUSE,    ///< LoadingState.fuse.
  LOADING_ALMOST,  ///< LoadingState.almost.
  LOADING_PACMAN,  ///< LoadingState.pacman.
  LOADING_CLASSIC, ///< LoadingState.classic.
  LOADING_PONG,    ///< LoadingState.pong.
  LOADING_DECODE,  ///< LoadingState.decode.
  LOADING_FISH,    ///< LoadingState.fish.
  LOADING_HEARTS,  ///< LoadingState.hearts.
  LOADING_BARCODE, ///< LoadingState.barcode.
  LOADING_BATTERY, ///< LoadingState.battery.
  LOADING_DISCO,   ///< LoadingState.disco.
  LOADING_BOWLING, ///< LoadingState.bowling.
  LOADING_POPCORN, ///< LoadingState.popcorn.
  LOADING_VOLUME,  ///< LoadingState.volume.
  ANIMAL_BUNNY,    ///< Animal.bunny.
  ANIMAL_WORM,     ///< Animal.worm.
  ANIMAL_FROG,     ///< Animal.frog.
  ANIMAL_LIZARD,   ///< Animal.lizard.
  ANIMAL_SPIDER,   ///< Animal.spider.
  ANIMAL_DUCKS,    ///< Animal.ducks.
  ANIMAL_SNAIL,    ///< Animal.snail.
  ANIMAL_BAT,      ///< Animal.bat.
  ANIMAL_MOUSE,    ///< Animal.mouse.
  ANIMAL_CRAB,     ///< Animal.crab.
  BLOOD_PULSE,     ///< BloodBar.pulse.
  BLOOD_DRIP,      ///< BloodBar.drip.
  BLOOD_DONOR,     ///< BloodBar.donor.
  BLOOD_STITCH,    ///< BloodBar.stitch.
  BLOOD_VEIN,      ///< BloodBar.vein.
  BLOOD_VIALS,     ///< BloodBar.vials.
  TOY_JINGLEBELLS, ///< Toy.jinglebells.
  TOY_SLEIGH,      ///< Toy.sleigh.
  TOY_TOYTRAIN,    ///< Toy.toytrain.
  TOY_TREES,       ///< Toy.trees.
  TOY_CANDYCANE,   ///< Toy.candycane.
  TOY_SNOWFALL,    ///< Toy.snowfall.
  TOY_SLINKY,      ///< Toy.slinky.
  TOY_REINDEER,    ///< Toy.reindeer.
  TOY_FIDGET,      ///< Toy.fidget.
  TOY_PRESENTS,    ///< Toy.presents.
};

/** @brief Stable case-sensitive family-qualified names, in preset ordinal order. */
inline constexpr std::array<std::string_view, 50> PROGRESS_EFFECT_NAMES{
  "LoadingState.smooth", "LoadingState.fade",    "LoadingState.water",   "LoadingState.bricks",
  "LoadingState.snake",  "LoadingState.train",   "LoadingState.domino",  "LoadingState.zip",
  "LoadingState.mow",    "LoadingState.lights",  "LoadingState.fuse",    "LoadingState.almost",
  "LoadingState.pacman", "LoadingState.classic", "LoadingState.pong",    "LoadingState.decode",
  "LoadingState.fish",   "LoadingState.hearts",  "LoadingState.barcode", "LoadingState.battery",
  "LoadingState.disco",  "LoadingState.bowling", "LoadingState.popcorn", "LoadingState.volume",
  "Animal.bunny",        "Animal.worm",          "Animal.frog",          "Animal.lizard",
  "Animal.spider",       "Animal.ducks",         "Animal.snail",         "Animal.bat",
  "Animal.mouse",        "Animal.crab",          "BloodBar.pulse",       "BloodBar.drip",
  "BloodBar.donor",      "BloodBar.stitch",      "BloodBar.vein",        "BloodBar.vials",
  "Toy.jinglebells",     "Toy.sleigh",           "Toy.toytrain",         "Toy.trees",
  "Toy.candycane",       "Toy.snowfall",         "Toy.slinky",           "Toy.reindeer",
  "Toy.fidget",          "Toy.presents",
};

/** @brief Resolve a stable family-qualified name without allocation or changing state.
 * @param name Exact name such as LoadingState.smooth, Animal.bunny or Toy.sleigh.
 * @return Matching preset, or no value for an unknown name.
 */
std::optional<ProgressEffectPreset> progressEffectPreset(std::string_view name) noexcept;

/** @brief Explicit presentation snapshot; it never owns work, a clock, a timer or callbacks. */
struct ProgressEffectState {
  ProgressState progress{
    ProgressMode::DETERMINATE}; ///< Authoritative state; indeterminate uses phase, failure/cancellation retain value.
  std::uint32_t frame{};        ///< Deterministic reference tick at thirty ticks per second; unsigned wrap is explicit.
  double completion{};  ///< Finite settling phase in [0,1] after value reaches one; not a new progress fraction.
  bool reducedMotion{}; ///< Use stationary frame zero while preserving the authoritative progress value.
};

/** @brief Owning geometry, width and palette defaults for prepared native progress effects. */
struct ProgressEffectOptions {
  WidthPolicy widthPolicy{}; ///< Must match the receiving renderer and tree.
  PrimitiveGlyphs glyphs{
    PrimitiveGlyphs::UNICODE_GLYPHS};  ///< Unicode one-cell artwork or a portable ASCII representation.
  std::int32_t preferredWidth{26};     ///< Nonnegative intrinsic width; the allocated viewport remains authoritative.
  std::int32_t preferredHeight{1};     ///< Nonnegative intrinsic height; use two rows for Toy artwork.
  std::size_t maxPreparedCells{16384}; ///< Positive complete viewport-area cap, checked before allocating.
  CellStyle background; ///< Manual normal appearance beneath the active theme; never an opaque fixed panel.
  std::optional<RgbColor> errorColor;   ///< Override red semantic artwork; default adapts to background luminance.
  std::optional<RgbColor> warningColor; ///< Override yellow semantic artwork; default adapts to background luminance.
  std::optional<RgbColor> successColor; ///< Override green semantic artwork; default adapts to background luminance.
  std::optional<RgbColor> accentColor;  ///< Override blue semantic artwork; default adapts to background luminance.
};

namespace detail {
struct ProgressEffectData;
struct ProgressEffectAccess;
} // namespace detail

/** @brief Owning explicitly prepared native progress artwork, with allocation-free paint.
 * Applications pass progress and time through prepareProgressEffect using their existing scheduler.
 * No threads or hidden polling are started. Resize requires preparation for the new final viewport.
 */
class ProgressEffect : public SizedWidget {
public:
  /** @brief Construct an unprepared surface; construction starts no animation.
   * @param options Owning width, palette and finite preparation policy.
   * @param policy Ordinary layout constraints, beneath explicit recipe sizing.
   */
  explicit ProgressEffect(ProgressEffectOptions options = {}, SizePolicy policy = DEFAULT_CONTENT_POLICY);
  /** @brief Release only owned glyphs and prepared cells. */
  ~ProgressEffect() override;
  ProgressEffect(const ProgressEffect &) = delete;
  ProgressEffect &operator=(const ProgressEffect &) = delete;
  /** @brief Report the preferred extent without reading application data.
   * @param available Offered extent; ordinary layout decides final clipping.
   * @return Configured preferred extent, or INVALID_ARGUMENT for invalid settings.
   */
  std::expected<CellSize, TreeError> measure(CellSize available) override;
  /** @brief Record the final local extent without reading clocks or allocating.
   * @param local Parent-local allocation; only its extent is retained.
   * @return Success for nonnegative geometry, or INVALID_GEOMETRY.
   */
  std::expected<void, TreeError> arrange(CellRect local) override;
  /** @brief Submit only owned one-cell glyphs, borrowing them until the tree frame ends.
   * @param context Borrowed synchronous rendering sink.
   * @return WOULD_BLOCK before preparation, INVALID_GEOMETRY after resize, or the unchanged sink result.
   */
  std::expected<void, TreeError> paint(PaintContext &context) override;
  /** @brief Supply owning manual defaults beneath theme declarations.
   * @return Normal surface defaults; artwork foreground resolves against the current theme.
   */
  ComputedStyle styleDefaults() const override;
  /** @brief Inspect the final prepared extent without allocations.
   * @return Last prepared size, or no value before successful preparation.
   */
  std::optional<CellSize> preparedSize() const noexcept;

private:
  friend struct detail::ProgressEffectAccess;
  ProgressEffectOptions options_;
  std::unique_ptr<detail::ProgressEffectData> prepared_;
  CellSize arranged_{};
  bool preparing_{};
};

/** @brief Prepare a complete bounded frame and atomically replace the previous presentation.
 * @param tree Borrowed UI-affine receiving owner, outside paint.
 * @param node Live effect surface belonging to tree.
 * @param preset Family-qualified artwork; unsupported enum values are rejected.
 * @param state Explicit progress/time/settling snapshot; no caller storage is retained.
 * @param viewport Final nonnegative extent; zero extents prepare an empty frame in constant work.
 * @return Checked tree error, INVALID_ARGUMENT for invalid states/options, WOULD_BLOCK above the area
 * cap or during reentry, or NO_MEMORY. Failure preserves the previous complete frame.
 * Hidden state clears artwork. Terminal states and reduced motion use a stationary reference tick.
 * Unicode glyphs whose complete width is not one cell use ASCII substitutes before publication.
 */
std::expected<void, TreeError> prepareProgressEffect(WidgetTree &tree, Node<ProgressEffect> node,
                                                     ProgressEffectPreset preset, ProgressEffectState state,
                                                     CellSize viewport);
} // namespace portals

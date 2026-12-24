// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#pragma once
#include <cstddef>
#include <expected>
#include <memory>
#include <portals/raster.hpp>
#include <portals/source_budget.hpp>
#include <stop_token>
#include <string_view>

namespace portals::drawing {
/** @brief Failure of validation, bounded admission, preparation or cancellation. */
enum class Error {
  INVALID_ARGUMENT,   ///< Empty owner, invalid UTF-8 or nonfinite/out-of-range geometry.
  RESOURCE_LIMIT,     ///< A configured command/text/scratch/pixel-work limit was exceeded.
  WOULD_BLOCK,        ///< The shared root cannot currently admit a reservation.
  ALLOCATION_FAILURE, ///< Native allocation failed after admission.
  CANCELLED,          ///< Cooperative cancellation rejected publication of the result.
  UNSUPPORTED_GLYPH,  ///< The embedded face does not contain a requested Unicode scalar.
  RASTER_FAILURE      ///< The output resource domain rejected an operation for another reason.
};

/** @brief Opaque RGB color channels, each in [0,255]. */
struct Color {
  unsigned char red{};   ///< Red channel.
  unsigned char green{}; ///< Green channel.
  unsigned char blue{};  ///< Blue channel.
};

/** @brief Cartesian position in output pixels; text uses this as its baseline origin. */
struct Point {
  double x{}; ///< Horizontal coordinate, positive to the right.
  double y{}; ///< Vertical coordinate, positive downwards.
};

/** @brief Horizontal advance, positive ascent/descent and conservative ink bounds in pixels.
 * Ink coordinates are relative to the baseline origin, with positive y down.
 * Bounds include one pixel of rounding allowance for fractional placement and are
 * zero for text with no visible ink. Advance is independent of overhang/ink bounds.
 */
struct TextMetrics {
  double advance{};   ///< Final pen advance, including kerning.
  double ascent{};    ///< Positive distance from baseline to the face ascent line.
  double descent{};   ///< Positive distance from baseline to the face descent line.
  double lineGap{};   ///< Face line-gap distance.
  double inkLeft{};   ///< Conservative leftmost ink coordinate, possibly negative.
  double inkTop{};    ///< Conservative upper ink coordinate, normally negative.
  double inkRight{};  ///< Conservative exclusive right ink coordinate.
  double inkBottom{}; ///< Conservative exclusive bottom ink coordinate.
};

/** @brief Limits for command storage, source text, font preparation and raster work. */
struct Limits {
  std::size_t maxCommands{256};                 ///< Preallocated command slots, not a process-memory cap.
  std::size_t maxTextBytes{16384};              ///< Preallocated total UTF-8 storage.
  std::size_t maxScratchBytes{4 * 1024 * 1024}; ///< Live glyph scratch, including allocation headers.
  std::size_t maxWork{64 * 1024 * 1024}; ///< Pixel-work cap: background/shape visits plus glyph bitmap and blend areas.
  double maxCoordinate{1000000};         ///< Largest absolute command coordinate in pixels.
  double maxFontHeight{256};             ///< Largest font height in pixels.
  double maxStrokeWidth{64};             ///< Largest stroke width in pixels.
};

namespace detail {
struct FontState;
struct SceneState;
} // namespace detail

/** @brief Immutable font lease; copies retain state and its source-budget credit.
 * Only verified embedded Noto Serif, Noto Sans and Noto Sans Mono assets are accepted.
 * This API is not an untrusted TrueType parser. Metrics may be read concurrently
 * from distinct handles.
 */
class Font {
public:
  /** @brief Construct an empty font lease. */
  Font() = default;
  /** @brief Admit an immutable face backed by the embedded, application-owned font.
   *
   * @param budget Root charging face state until the last lease is destroyed.
   *
   * @return Font or a typed admission/allocation failure; no filesystem access.
   */
  static std::expected<Font, Error> builtinSerif(std::shared_ptr<SourceBudget> budget);
  /** @brief Admit the immutable embedded Noto Sans Regular face.
   * @param budget Root charging face state until the last lease is destroyed.
   * @return Font or a typed admission/allocation failure; no filesystem access.
   */
  static std::expected<Font, Error> builtinSans(std::shared_ptr<SourceBudget> budget);
  /** @brief Admit the immutable embedded Noto Sans Mono Regular face.
   * @param budget Root charging face state until the last lease is destroyed.
   * @return Font or a typed admission/allocation failure; no filesystem access.
   */
  static std::expected<Font, Error> builtinMono(std::shared_ptr<SourceBudget> budget);
  /** @brief Measure validated UTF-8 using the same advances and kerning as rasterization.
   *
   * @param text Single-line UTF-8; at most 16384 bytes, without controls or missing glyphs.
   *
   * @param pixelHeight Positive finite ascent-to-descent height, at most 256 pixels.
   *
   * @return Baseline metrics or INVALID_ARGUMENT/UNSUPPORTED_GLYPH.
   */
  std::expected<TextMetrics, Error> measure(std::string_view text, double pixelHeight) const;
  /** @brief Test whether this lease owns a face.
   * @return Whether it is nonempty. */
  bool valid() const noexcept;

private:
  friend class Builder;
  friend class Scene;
  /** @brief Admit one of this translation unit's verified static font arrays.
   * @param bytes Valid built-in bytes with process lifetime; never caller-controlled.
   * @param budget Root charging state until the last owning lease is destroyed.
   * @return Immutable lease or a typed validation/admission/allocation failure.
   */
  static std::expected<Font, Error> fromBuiltin(const unsigned char *bytes, std::shared_ptr<SourceBudget> budget);
  explicit Font(std::shared_ptr<const detail::FontState> state);
  std::shared_ptr<const detail::FontState> state_;
};

/** @brief Immutable owning display list; copied handles retain fonts, text and credits. */
class Scene {
public:
  /** @brief Construct an empty scene. */
  Scene() = default;
  /** @brief Rasterize directly into an admitted RGB24 buffer, publishing only complete output.
   *
   * @param context Caller-owned output domain. Output uses this domain's budget;
   * command/font/scratch storage remains charged to the builder's root.
   *
   * @param extent Positive output dimensions admitted by context and this scene's work cap.
   *
   * @param background Opaque background onto which glyph coverage is composited.
   *
   * @param stop Cooperative cancellation checked between bounded glyphs and scanlines.
   *
   * @return Immutable RGB owner or a typed error. No scene or caller context is retained.
   */
  std::expected<RasterImage, Error> render(const RasterContext &context, RasterExtent extent, Color background,
                                           std::stop_token stop = {}) const;
  /** @brief Test whether this handle owns a display list.
   * @return Whether it is nonempty. */
  bool valid() const noexcept;

private:
  friend class Builder;
  explicit Scene(std::shared_ptr<const detail::SceneState> state);
  std::shared_ptr<const detail::SceneState> state_;
};

/** @brief Move-only builder; storage is admitted once and never grows beyond its limits. */
class Builder {
public:
  /** @brief Construct an empty builder. */
  Builder() = default;
  /** @brief Transfer the mutable list and empty the source.
   *
   * @param other Builder to consume without copying commands or text.
   */
  Builder(Builder &&other) noexcept = default;
  /** @brief Transfer mutable ownership.
   * @param other Builder to consume.
   * @return This builder. */
  Builder &operator=(Builder &&other) noexcept = default;
  /** @brief Prevent copying mutable builder ownership.
   *
   * @param other Builder whose mutable state cannot be aliased.
   */
  Builder(const Builder &other) = delete;
  /** @brief Reserve fixed command/text capacities before allocating them.
   *
   * @param budget Root owning all command/text/font scratch credits.
   *
   * @param limits Positive finite bounds for this display list and its rendering.
   *
   * @return Empty mutable list or a typed validation/admission/allocation failure.
   */
  static std::expected<Builder, Error> create(std::shared_ptr<SourceBudget> budget, Limits limits = {});
  /** @brief Append a line.
   * @param from First endpoint in pixels.
   * @param to Last endpoint in pixels.
   *
   * @param width Positive stroke width in pixels.
   * @param color Opaque stroke color.
   *
   * @return Success or validation/capacity error; failure does not append.
   */
  std::expected<void, Error> line(Point from, Point to, double width, Color color);
  /** @brief Append an axis-aligned filled rectangle.
   *
   * @param origin Top-left pixel position.
   * @param width Positive pixel width.
   *
   * @param height Positive pixel height.
   * @param color Opaque fill color.
   *
   * @return Success or validation/capacity error; failure does not append.
   */
  std::expected<void, Error> rectangle(Point origin, double width, double height, Color color);
  /** @brief Append text retaining the font and copying UTF-8 before returning.
   *
   * @param font Nonempty face on this builder's budget root.
   *
   * @param value Single-line validated UTF-8; controls and missing glyphs are rejected.
   *
   * @param baseline Left baseline position in pixels.
   * @param pixelHeight Positive font height in pixels.
   *
   * @param color Opaque glyph color.
   *
   * @return Success or validation/capacity error; failure leaves the list unchanged.
   */
  std::expected<void, Error> text(const Font &font, std::string_view value, Point baseline, double pixelHeight,
                                  Color color);
  /** @brief Transfer this list into immutable ownership without copying.
   *
   * @return Owning scene or INVALID_ARGUMENT if already empty. Builder becomes empty on success.
   */
  std::expected<Scene, Error> finish() &&;

private:
  explicit Builder(std::shared_ptr<detail::SceneState> state);
  std::shared_ptr<detail::SceneState> state_;
};
} // namespace portals::drawing

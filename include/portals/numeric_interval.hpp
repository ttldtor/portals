// Copyright (c) 2027 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#pragma once

#include <portals/numeric.hpp>

#include <algorithm>
#include <cmath>

namespace portals {

/** @brief Select one endpoint of an ordered numeric interval. */
enum class IntervalThumb {
  LOWER, ///< Change only the lower endpoint.
  UPPER  ///< Change only the upper endpoint.
};

/** @brief Owning snapshot of an ordered pair that shares one validated numeric range.
 * Equal endpoints represent a single selected value. Exact assignments may be between user ticks.
 */
class NumericInterval {
public:
  /** @brief Select the full default 0..100 range with step one. */
  NumericInterval() = default;

  /** @brief Validate both endpoints against one numeric configuration.
   * @param lower Finite lower endpoint in range.
   * @param upper Finite upper endpoint in range and no smaller than lower.
   * @param range Inclusive finite domain with a representable step.
   * @return Owning exact interval, numeric validation error, or INVALID_RANGE for reversed endpoints.
   */
  static std::expected<NumericInterval, NumericError> create(double lower, double upper, NumericRange range = {}) {
    const auto value = NumericValue::create(lower, range);

    if (!value) {
      return std::unexpected(value.error());
    }

    const auto checkedUpper = value->withValue(upper);

    if (!checkedUpper) {
      return std::unexpected(checkedUpper.error());
    }

    if (lower > upper) {
      return std::unexpected(NumericError::INVALID_RANGE);
    }

    return NumericInterval(lower, upper, range);
  }

  /** @return The lower endpoint as an independent numeric value. */
  double lower() const noexcept {
    return lower_;
  }

  /** @return The upper endpoint as an independent numeric value. */
  double upper() const noexcept {
    return upper_;
  }

  /** @return Owning copy of the validated domain and user step. */
  NumericRange range() const noexcept {
    return range_;
  }

  /** @brief Replace both endpoints together without snapping or modifying this snapshot.
   * @param lower New finite lower endpoint in range.
   * @param upper New finite upper endpoint in range and no smaller than lower.
   * @return Replacement preserving the domain or the validation error from create().
   */
  std::expected<NumericInterval, NumericError> withEndpoints(double lower, double upper) const {
    return create(lower, upper, range_);
  }

  /** @brief Snap a pointer candidate to the normal numeric grid, then stop at the opposite endpoint.
   * @param thumb Endpoint being moved.
   * @param candidate Finite candidate in domain units. Outlying values saturate to the domain bounds.
   * @return Replacement, NOT_FINITE for non-finite candidates, or OUT_OF_RANGE for an invalid thumb.
   */
  std::expected<NumericInterval, NumericError> moved(IntervalThumb thumb, double candidate) const noexcept {
    if (!validThumb(thumb)) {
      return std::unexpected(NumericError::OUT_OF_RANGE);
    }

    if (!std::isfinite(candidate)) {
      return std::unexpected(NumericError::NOT_FINITE);
    }

    return clampedThumb(thumb, detail::snapNumeric(range_, candidate));
  }

  /** @brief Change one endpoint by user steps, retaining its off-grid offset until a bound is met.
   * @param thumb Endpoint being moved.
   * @param direction Sign of the movement. Zero leaves the interval unchanged.
   * @param steps Number of steps. Zero leaves the interval unchanged and huge counts saturate.
   * @return Replacement clamped at the opposite endpoint, or OUT_OF_RANGE for an invalid thumb.
   */
  std::expected<NumericInterval, NumericError> stepped(IntervalThumb thumb, int direction, std::uint64_t steps = 1) const {
    if (!validThumb(thumb)) {
      return std::unexpected(NumericError::OUT_OF_RANGE);
    }

    const auto current = NumericValue::create(thumb == IntervalThumb::LOWER ? lower_ : upper_, range_);

    if (!current) {
      return std::unexpected(current.error());
    }

    return clampedThumb(thumb, detail::nudgeNumeric(*current, direction, steps));
  }

  /** @param other Snapshot to compare with this one.
   * @return True when both endpoints and the complete numeric domain agree.
   */
  bool operator==(const NumericInterval &other) const = default;

private:
  NumericInterval(double lower, double upper, NumericRange range) noexcept : lower_(lower), upper_(upper), range_(range) {}

  static bool validThumb(IntervalThumb thumb) noexcept {
    return thumb == IntervalThumb::LOWER || thumb == IntervalThumb::UPPER;
  }

  NumericInterval clampedThumb(IntervalThumb thumb, double candidate) const noexcept {
    if (thumb == IntervalThumb::LOWER) {
      return NumericInterval(std::min(candidate, upper_), upper_, range_);
    }

    return NumericInterval(lower_, std::max(candidate, lower_), range_);
  }

  double lower_{NumericRange{}.minimum};
  double upper_{NumericRange{}.maximum};
  NumericRange range_{};
};
} // namespace portals

// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>
#include <portals/progress_animation.hpp>

#include <array>
#include <limits>

using namespace portals;
using namespace std::chrono_literals;

TEST_CASE("cadence adapts to geometric length and remains within rounded frame-rate bounds") {
  CHECK(progressPerimeterCells({80, 25}) == 206);
  CHECK(progressPerimeterCells({32, 18}) == 96);
  CHECK(progressAnimationInterval(206) == 30ms);
  CHECK(progressAnimationInterval(96) == 34ms);
  CHECK(progressAnimationInterval(596) == 17ms);
  CHECK(progressAnimationInterval(96, {6000ms, 33, 60}) == 31ms);
  CHECK(progressAnimationInterval(206, {6000ms, 33, 60}) == 30ms);
  CHECK(progressAnimationInterval(1) == 34ms);
  CHECK(progressAnimationInterval(206, {12000ms, 20, 40}) == 50ms);
  CHECK(progressAnimationInterval(206, {1ms, 30, 60}) == 17ms);
  CHECK(progressPerimeterCells({1, 5}) == 5);
  CHECK(progressPerimeterCells({5, 1}) == 5);
  CHECK(progressPerimeterCells({1, 1}) == 1);
  CHECK(progressPerimeterCells({0, 7}) == 0);
  CHECK(progressPerimeterCells({-1, 7}) == 0);
}

TEST_CASE("every delivered update advances exactly one cell including wrapping and resized paths") {
  for (const auto count : std::array<std::uint64_t, 7>{1, 2, 3, 96, 206, 596, MAX_PROGRESS_ANIMATION_CELLS}) {
    double phase{};
    std::uint64_t previous{};

    for (int step = 0; step < 1000; ++step) {
      const auto advanced = advanceProgressPhase(phase, count);

      REQUIRE(advanced);
      const auto current = static_cast<std::uint64_t>(*advanced * static_cast<double>(count));

      CHECK(current == (previous + 1) % count);
      CHECK(*advanced >= 0);
      CHECK(*advanced < 1);
      phase = *advanced;
      previous = current;
    }
  }

  const auto before = .73;
  const auto resized = advanceProgressPhase(before, 96);

  REQUIRE(resized);
  CHECK(static_cast<std::uint64_t>(*resized * 96) == static_cast<std::uint64_t>(before * 96) + 1);
  CHECK(advanceProgressPhase(1, 96) == advanceProgressPhase(0, 96));
}

TEST_CASE("invalid policies and phases are rejected without arithmetic overflow") {
  CHECK_FALSE(progressAnimationInterval(0));
  CHECK_FALSE(progressAnimationInterval(MAX_PROGRESS_ANIMATION_CELLS + 1));
  CHECK_FALSE(progressAnimationInterval(96, {0ms, 30, 60}));
  CHECK_FALSE(progressAnimationInterval(96, {-1ms, 30, 60}));
  CHECK_FALSE(progressAnimationInterval(96, {6s, 0, 60}));
  CHECK_FALSE(progressAnimationInterval(96, {6s, 60, 30}));
  CHECK_FALSE(progressAnimationInterval(96, {6s, 30, 1001}));
  CHECK_FALSE(advanceProgressPhase(-.1, 96));
  CHECK_FALSE(advanceProgressPhase(1.1, 96));
  CHECK_FALSE(advanceProgressPhase(std::numeric_limits<double>::quiet_NaN(), 96));
  CHECK_FALSE(advanceProgressPhase(std::numeric_limits<double>::infinity(), 96));
  CHECK_FALSE(advanceProgressPhase(0, 0));
  CHECK_FALSE(advanceProgressPhase(0, MAX_PROGRESS_ANIMATION_CELLS + 1));
  CHECK(progressAnimationInterval(96, {std::chrono::milliseconds::max(), 30, 60}) == 34ms);
}

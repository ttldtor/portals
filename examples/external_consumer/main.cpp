// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/sixel.hpp>
#include <portals/version.hpp>

#if defined(PORTALS_CONSUMER_REQUIRE_DRAWING)
#  include <portals/drawing.hpp>
#endif

#include <iostream>

int main() {
  const auto version = portals::version();
  const auto renderer = portals::createSixelRenderer({1, 1, true, true, true, true});

#if defined(PORTALS_CONSUMER_REQUIRE_DRAWING)
  const auto budget = portals::SourceBudget::create();
  if (!budget || !portals::drawing::Font::builtinSerif(*budget))
    return 1;
#endif

  std::cout << "Portals " << version.major << '.' << version.minor << '.' << version.patch << '\n';

  return renderer && version.major == EXPECTED_PORTALS_VERSION_MAJOR && version.minor == EXPECTED_PORTALS_VERSION_MINOR &&
                 version.patch == EXPECTED_PORTALS_VERSION_PATCH
             ? 0
             : 1;
}

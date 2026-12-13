// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/sixel.hpp>
#include <portals/version.hpp>

#include <iostream>

int main() {
  const auto version = portals::version();
  const auto renderer = portals::createSixelRenderer({1, 1, true, true, true, true});

  std::cout << "Portals " << version.major << '.' << version.minor << '.' << version.patch << '\n';

  return renderer && version.major == EXPECTED_PORTALS_VERSION_MAJOR && version.minor == EXPECTED_PORTALS_VERSION_MINOR &&
                 version.patch == EXPECTED_PORTALS_VERSION_PATCH
             ? 0
             : 1;
}

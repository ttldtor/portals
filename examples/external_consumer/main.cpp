// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/version.hpp>

#include <iostream>

int main() {
  const auto version = portals::version();

  std::cout << "Portals " << version.major << '.' << version.minor << '.' << version.patch << '\n';

  return version.major == EXPECTED_PORTALS_VERSION_MAJOR && version.minor == EXPECTED_PORTALS_VERSION_MINOR &&
                 version.patch == EXPECTED_PORTALS_VERSION_PATCH
             ? 0
             : 1;
}

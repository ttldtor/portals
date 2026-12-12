// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/sixel.hpp>

#include <cstdlib>
#include <string_view>

int main() {
  using namespace portals;
  auto resources = RasterContext::create();
  auto renderer = createSixelRenderer({1, 1, true, true, true, true});

  if (!resources || !renderer) {
    return EXIT_FAILURE;
  }

  auto buffer = resources->makeBuffer({2, 2});
  auto clip = CellRect::from({}, {2, 2});

  if (!buffer || !clip) {
    return EXIT_FAILURE;
  }

  auto image = std::move(*buffer).seal();

  if (!image) {
    return EXIT_FAILURE;
  }

  RasterPreparation preparation;
  const RasterPaintGeometry geometry{{10, 20}, 1, RasterGeometryProvenance::EXPLICIT_OVERRIDE, resources->domainId()};
  const RasterCommand command{*image, {0, 0, 2, 2}, {1, 1, 2, 2}, {1, 1, 2, 2}, *clip, geometry};
  auto payload = (*renderer)->prepare(command, preparation, {});

  if (!payload) {
    return EXIT_FAILURE;
  }

  const auto bytes = payload->bytes();
  const std::string_view encoded{reinterpret_cast<const char *>(bytes.data()), bytes.size()};

  return encoded.starts_with("\x1bP0;1;0q\"1;1;3;3") && encoded.ends_with("\x1b\\") ? EXIT_SUCCESS : EXIT_FAILURE;
}

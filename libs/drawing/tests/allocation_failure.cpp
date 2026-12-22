// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define PORTALS_DRAWING_TEST_ALLOCATIONS
#include "../src/drawing.cpp"
#include <iostream>

int main() {
  using namespace portals;
  using namespace portals::drawing;
  auto root = SourceBudget::create({.maxBytes = 16 * 1024 * 1024});
  if (!root)
    return 1;
  auto font = Font::builtinSerif(*root);
  auto builder = Builder::create(*root);
  if (!font || !builder || !builder->text(*font, "W", {10, 240}, 256, {}))
    return 2;
  auto metrics = font->measure("W", 256);
  if (!metrics)
    return 3;
  const auto glyphWidth = std::size_t(metrics->inkRight - metrics->inkLeft - 2);
  if (glyphWidth <= 64)
    return 4;
  auto scene = std::move(*builder).finish();
  auto context = RasterContext::create({.budget = *root});
  if (!scene || !context)
    return 5;
  allocationOrdinal = 0;
  {
    auto image = scene->render(*context, {300, 300}, {255, 255, 255});
    if (!image)
      return 6;
  }
  const auto allocations = allocationOrdinal;
  if (!allocations || allocations > std::size(allocationSizes))
    return 7;
  const auto scanlineBytes = (glyphWidth * 2 + 1) * sizeof(float);
  bool scanlineVisited = false;
  for (std::size_t i = 0; i < allocations; ++i)
    scanlineVisited |= allocationSizes[i] == scanlineBytes;
  if (!scanlineVisited)
    return 8;
  const auto bytes = (*root)->usage().bytes;
  for (std::size_t ordinal = 1; ordinal <= allocations; ++ordinal) {
    allocationOrdinal = 0;
    failAllocationOrdinal = ordinal;
    auto denied = scene->render(*context, {300, 300}, {255, 255, 255});
    if (denied || denied.error() != Error::ALLOCATION_FAILURE)
      return 9;
    if ((*root)->usage().bytes != bytes)
      return 10;
  }
  failAllocationOrdinal = 0;
  auto limitedBuilder = Builder::create(*root, {.maxWork = 1});
  if (!limitedBuilder || !limitedBuilder->text(*font, "W", {0, 0}, 256, {}))
    return 11;
  auto limitedScene = std::move(*limitedBuilder).finish();
  if (!limitedScene)
    return 12;
  allocationOrdinal = 0;
  auto overWork = limitedScene->render(*context, {1, 1}, {255, 255, 255});
  if (overWork || overWork.error() != Error::RESOURCE_LIMIT || allocationOrdinal != 0)
    return 13;
  std::cout << "Denied each of " << allocations
            << " glyph allocations, including wide scanline, without leaked credits\n";
}

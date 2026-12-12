// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/scene_frame.hpp>

#include <cstdlib>
#include <iostream>
#include <type_traits>

template <class T, class E> T require(std::expected<T, E> result) {
  if (!result) {
    std::cerr << "Scene preparation failed.\n";
    std::exit(EXIT_FAILURE);
  }

  if constexpr (!std::is_void_v<T>) {
    return std::move(*result);
  }
}

int main() {
  using namespace portals;

  auto resources = require(RasterContext::create());
  auto image = require(std::move(require(resources.makeBuffer({2, 2}))).seal());
  const RasterPaintGeometry geometry{{8, 16}, 1, RasterGeometryProvenance::EXPLICIT_OVERRIDE, resources.domainId()};
  const auto viewport = require(CellRect::from({}, {20, 4}));
  auto scene = require(SceneFrame::from(viewport.size(), {}, geometry, {1, 1, 1, 1, 1}));

  require(scene.submit(RasterCommand{image, {0, 0, 2, 2}, {0, 0, 32, 32}, {0, 0, 32, 32}, viewport, geometry}));

  {
    auto caption = require(GraphemeText::from("Caption above image"));
    const RenderCommand text = TextCommand{{0, 1}, caption, viewport};

    require(scene.submit(std::span<const RenderCommand>(&text, 1)));
  }

  // The temporary caption is already gone. Preparation needs no widget or text borrow.
  auto prepared = require(prepareSceneFrame(scene));

  std::cout << "Prepared " << prepared.cells().size().width << 'x' << prepared.cells().size().height << " cells and "
            << prepared.rasters().size() << " visible image tile(s); no terminal output.\n";

  return EXIT_SUCCESS;
}

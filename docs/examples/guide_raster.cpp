// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/canvas.hpp>

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <optional>

// An embedding host owns this bounded one-command collector.
// Application's default renderer accepts only cell commands; mixed mode is opt-in.
class Capture final : public portals::PaintContext, public portals::RasterPaintContext {
public:
  explicit Capture(std::uint64_t domain) : domain_(domain) {
  }

  std::expected<void, portals::TreeError> submit(std::span<const portals::RenderCommand>) override {
    return {};
  }

  portals::RasterPaintContext *rasterPaint() noexcept override {
    return this;
  }

  portals::RasterPaintGeometry geometry() const noexcept override {
    return {{8, 16}, 1, portals::RasterGeometryProvenance::EXPLICIT_OVERRIDE, domain_};
  }

  std::expected<void, portals::RasterError> submit(portals::RasterCommand command) override {
    image = std::move(command);

    return {};
  }

  std::optional<portals::RasterCommand> image;

private:
  std::uint64_t domain_;
};

int main() {
  auto resources = portals::RasterContext::create();

  if (!resources) {
    return EXIT_FAILURE;
  }

  auto buffer = resources->makeBuffer({2, 2});

  if (!buffer) {
    return EXIT_FAILURE;
  }

  std::ranges::fill(buffer->pixels(), std::uint8_t{96});

  auto image = std::move(*buffer).seal();
  auto clip = portals::CellRect::from({}, {4, 2});

  if (!image || !clip) {
    return EXIT_FAILURE;
  }

  Capture capture(resources->domainId());
  portals::Canvas canvas(capture, *clip);

  auto submitted = canvas.image(*image, {0, 0, 32, 32});

  if (!submitted || !capture.image) {
    return EXIT_FAILURE;
  }

  image = portals::RasterImage{};
  resources->close();

  std::cout << "Captured " << capture.image->image.pixels().size() << " owning RGB bytes; no terminal output.\n";

  return EXIT_SUCCESS;
}

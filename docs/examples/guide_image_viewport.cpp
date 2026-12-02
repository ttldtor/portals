// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <array>
#include <cstdlib>
#include <future>
#include <iostream>
#include <optional>
#include <portals/image_viewport_source.hpp>
#include <portals/ui_image_viewport.hpp>
#include <portals/ui_mount.hpp>

using namespace portals;

//! [image-viewport-provider]
class Gradient final : public ImageViewportProvider {
public:
  Gradient(SourceCredit credit, std::shared_ptr<SourceBudget> root, std::shared_ptr<RasterContext> images)
      : credit_(std::move(credit)), root_(std::move(root)), images_(std::move(images)) {
  }

  std::shared_ptr<SourceBudget> budget() const noexcept override {
    return root_;
  }

  std::expected<ImageViewportMetadata, SourceError> metadata(std::uint64_t revision, std::stop_token stop) override {
    if (stop.stop_requested())
      return std::unexpected(SourceError::CANCELLED);
    if (revision != 1)
      return std::unexpected(SourceError::REVISION_CHANGED);
    return ImageViewportMetadata{1, {12000, 18000}};
  }

  std::expected<ImageViewportSample, SourceError> sample(const ImageViewportSampleRequest &request,
                                                         std::stop_token stop) override {
    if (request.revision != 1)
      return std::unexpected(SourceError::REVISION_CHANGED);
    auto buffer = images_->makeBuffer({request.crop.width, request.crop.height});
    if (!buffer)
      return std::unexpected(SourceError::WOULD_BLOCK);
    auto pixels = buffer->pixels();
    for (std::int32_t y = 0; y < request.crop.height; ++y) {
      if (stop.stop_requested())
        return std::unexpected(SourceError::CANCELLED);
      for (std::int32_t x = 0; x < request.crop.width; ++x) {
        const auto offset = (static_cast<std::size_t>(y) * request.crop.width + x) * 3;
        pixels[offset] =
          static_cast<std::uint8_t>(static_cast<std::uint64_t>(request.crop.x + x) * 255 / request.scaledExtent.width);
        pixels[offset + 1] =
          static_cast<std::uint8_t>(static_cast<std::uint64_t>(request.crop.y + y) * 255 / request.scaledExtent.height);
        pixels[offset + 2] = 96;
      }
    }
    auto image = std::move(*buffer).seal();
    if (!image)
      return std::unexpected(SourceError::CLOSED);
    return ImageViewportSample{1, std::move(*image)};
  }

private:
  SourceCredit credit_;
  std::shared_ptr<SourceBudget> root_;
  std::shared_ptr<RasterContext> images_;
};

//! [image-viewport-provider]

//! [image-viewport-mount]
std::expected<void, ManagedError> mountImage(ManagedScene &scene, std::shared_ptr<ImageViewportSource> source,
                                             ui::Ref<ImageViewport> image) {
  // The host already owns native raster setup and the existing background executor.
  auto mounted = ui::mount(scene, ui::imageViewport(image, std::move(source), 1,
                                                    {.initial = {.mode = ImageViewportMode::FIT_WIDTH, .pan = {}}})
                                    .flex(1));
  if (!mounted)
    return std::unexpected(mounted.error());
  return {};
}

//! [image-viewport-mount]

int main() {
  auto budget = SourceBudget::create();
  if (!budget)
    return EXIT_FAILURE;
  auto resources = RasterContext::create({.budget = *budget});
  if (!resources)
    return EXIT_FAILURE;
  auto images = std::make_shared<RasterContext>(std::move(*resources));
  auto providerCredit = (*budget)->reserve({4096, 0, 0, 0});
  if (!providerCredit)
    return EXIT_FAILURE;
  auto provider = std::make_shared<Gradient>(std::move(*providerCredit), *budget, images);
  auto source = ImageViewportSource::create(provider, *budget, images->domainId());
  if (!source)
    return EXIT_FAILURE;

  ImageViewportRequest request{(*source)->resource(),
                               1,
                               1,
                               {30, 10},
                               {{8, 16}, 1, RasterGeometryProvenance::EXPLICIT_OVERRIDE, images->domainId()},
                               {.mode = ImageViewportMode::FIT_WIDTH, .pan = {}},
                               std::nullopt};
  auto prepared = std::async(std::launch::async, [owner = *source, request] {
                    return owner->prepare(request);
                  }).get();
  if (!prepared)
    return EXIT_FAILURE;
  std::cout << "Logical original " << (*prepared)->metadata.originalExtent.width << 'x'
            << (*prepared)->metadata.originalExtent.height << "; owning tile " << (*prepared)->tile.extent().width
            << 'x' << (*prepared)->tile.extent().height << '\n';
  return (*prepared)->tile.extent() == RasterExtent{240, 160} ? EXIT_SUCCESS : EXIT_FAILURE;
}

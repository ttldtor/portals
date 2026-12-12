// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#pragma once
#include <algorithm>
#include <atomic>
#include <doctest.h>
#include <functional>
#include <future>
#include <portals/image_viewport_source.hpp>
#include <stdexcept>

namespace image_viewport_test {
using namespace portals;

template <class T, class E> T take(std::expected<T, E> value) {
  REQUIRE(value);
  if constexpr (!std::is_void_v<T>)
    return std::move(*value);
}

template <class F> auto worker(F function) {
  return std::async(std::launch::async, std::move(function)).get();
}
enum class Fault {
  NONE,
  FAILED,
  WRONG_DOMAIN,
  WRONG_ROOT,
  WRONG_EXTENT,
  WRONG_REVISION,
  CHANGED_METADATA,
  ALLOCATION,
  EXCEPTION
};

struct Provider final : ImageViewportProvider {
  SourceCredit credit;
  std::shared_ptr<SourceBudget> root;
  std::shared_ptr<RasterContext> images;
  RasterExtent original{2000, 3000};
  std::uint64_t revision{1};
  std::uint8_t color{64};
  Fault fault{};
  std::atomic<unsigned> metadataCalls{}, sampleCalls{}, active{}, maxActive{};
  std::function<void()> metadataHook;

  Provider(SourceCredit c, std::shared_ptr<SourceBudget> b, std::shared_ptr<RasterContext> r)
      : credit(std::move(c)), root(std::move(b)), images(std::move(r)) {
  }

  struct Guard {
    Provider &owner;

    explicit Guard(Provider &p) : owner(p) {
      const auto count = ++owner.active;
      auto maximum = owner.maxActive.load();
      while (maximum < count && !owner.maxActive.compare_exchange_weak(maximum, count)) {
      }
    }

    ~Guard() {
      --owner.active;
    }
  };

  std::shared_ptr<SourceBudget> budget() const noexcept override {
    return root;
  }

  std::expected<ImageViewportMetadata, SourceError> metadata(std::uint64_t requested, std::stop_token stop) override {
    Guard guard(*this);
    const auto call = ++metadataCalls;
    if (metadataHook)
      metadataHook();
    if (stop.stop_requested())
      return std::unexpected(SourceError::CANCELLED);
    if (requested != revision)
      return std::unexpected(SourceError::REVISION_CHANGED);
    auto dimensions = original;
    if (fault == Fault::CHANGED_METADATA && call % 2 == 0)
      ++dimensions.width;
    return ImageViewportMetadata{requested, dimensions};
  }

  std::expected<ImageViewportSample, SourceError> sample(const ImageViewportSampleRequest &request,
                                                         std::stop_token stop) override {
    Guard guard(*this);
    ++sampleCalls;
    if (stop.stop_requested())
      return std::unexpected(SourceError::CANCELLED);
    if (fault == Fault::FAILED)
      return std::unexpected(SourceError::IO_ERROR);
    if (fault == Fault::ALLOCATION)
      throw std::bad_alloc();
    if (fault == Fault::EXCEPTION)
      throw std::runtime_error("provider");
    auto context = images;
    if (fault == Fault::WRONG_DOMAIN)
      context = std::make_shared<RasterContext>(take(RasterContext::create({.budget = root})));
    if (fault == Fault::WRONG_ROOT)
      context = std::make_shared<RasterContext>(take(RasterContext::create({.budget = take(SourceBudget::create())})));
    RasterExtent extent{request.crop.width, request.crop.height};
    if (fault == Fault::WRONG_EXTENT)
      ++extent.width;
    auto buffer = context->makeBuffer(extent);
    if (!buffer)
      return std::unexpected(SourceError::WOULD_BLOCK);
    std::ranges::fill(buffer->pixels(), color);
    auto image = std::move(*buffer).seal();
    if (!image)
      return std::unexpected(SourceError::CLOSED);
    return ImageViewportSample{fault == Fault::WRONG_REVISION ? request.revision + 1 : request.revision,
                               std::move(*image)};
  }
};

inline std::shared_ptr<Provider> provider(std::shared_ptr<SourceBudget> root, std::shared_ptr<RasterContext> images) {
  auto credit = take(root->reserve({4096, 0, 0, 0}));
  return std::make_shared<Provider>(std::move(credit), std::move(root), std::move(images));
}

struct SourceFixture {
  std::shared_ptr<SourceBudget> root = take(SourceBudget::create({.maxBytes = 32 * 1024 * 1024}));
  std::shared_ptr<RasterContext> images =
    std::make_shared<RasterContext>(take(RasterContext::create({.budget = root})));
  std::shared_ptr<Provider> input = provider(root, images);
  std::shared_ptr<ImageViewportSource> source = take(ImageViewportSource::create(input, root, images->domainId()));

  ImageViewportRequest request() const {
    return {source->resource(),
            1,
            1,
            {8, 6},
            {{1, 2}, 1, RasterGeometryProvenance::EXPLICIT_OVERRIDE, images->domainId()},
            {}};
  }

  auto prepare(ImageViewportRequest request) {
    return worker([s = source, request] {
      return s->prepare(request);
    });
  }
};
} // namespace image_viewport_test

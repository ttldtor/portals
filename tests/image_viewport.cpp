// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "image_viewport_fixture.hpp"
#include <chrono>
#include <condition_variable>
#include <limits>
#include <mutex>
#include <thread>
using namespace image_viewport_test;
using namespace std::chrono_literals;

TEST_CASE("viewport fit modes and zoom use checked half-open scaled crops") {
  ImageViewportRequest request;
  request.viewport = {100, 50};
  request.geometry = {{1, 1}, 1, RasterGeometryProvenance::EXPLICIT_OVERRIDE, 1};
  auto page = take(imageViewportPlacement({1000, 2000}, request));
  CHECK(page.scaledExtent == RasterExtent{25, 50});
  CHECK(page.crop == ImagePixelRect{0, 0, 25, 50});
  CHECK(page.atTop);
  CHECK(page.atBottom);
  request.settings.mode = ImageViewportMode::FIT_WIDTH;
  auto width = take(imageViewportPlacement({1000, 2000}, request));
  CHECK(width.scaledExtent == RasterExtent{100, 200});
  CHECK(width.crop == ImagePixelRect{0, 0, 100, 50});
  CHECK_FALSE(width.atBottom);
  request.settings.mode = ImageViewportMode::ACTUAL_SIZE;
  auto actual = take(imageViewportPlacement({1000, 2000}, request));
  CHECK(actual.scaledExtent == RasterExtent{1000, 2000});
  request.settings.zoomPercent = 200;
  request.settings.pan = {std::numeric_limits<std::int64_t>::max(), std::numeric_limits<std::int64_t>::max()};
  auto end = take(imageViewportPlacement({1000, 2000}, request));
  CHECK(end.crop == ImagePixelRect{1900, 3950, 100, 50});
  CHECK(end.atRight);
  CHECK(end.atBottom);
}

TEST_CASE("viewport rounding and normalized resize anchor are explicit") {
  ImageViewportRequest request;
  request.viewport = {2, 3};
  request.geometry = {{1, 1}, 1, RasterGeometryProvenance::EXPLICIT_OVERRIDE, 1};
  CHECK(take(imageViewportPlacement({3, 5}, request)).scaledExtent == RasterExtent{2, 3});
  request.viewport = {100, 50};
  request.settings.mode = ImageViewportMode::ACTUAL_SIZE;
  request.settings.pan = {700, 1300};
  auto original = take(imageViewportPlacement({1000, 2000}, request));
  request.viewport = {60, 30};
  request.anchor = original.anchor;
  auto resized = take(imageViewportPlacement({1000, 2000}, request));
  CHECK(std::abs(resized.anchor.x - original.anchor.x) <= 1.0 / 1000);
  CHECK(std::abs(resized.anchor.y - original.anchor.y) <= 1.0 / 2000);
  CHECK(resized.pan == ImageViewportPan{720, 1310});
}

TEST_CASE("logical original can exceed raster limit while one tile stays bounded") {
  SourceFixture f;
  f.input->original = {6000, 8000};
  auto request = f.request();
  request.viewport = {1280, 720};
  request.geometry.units_per_cell = {1, 1};
  auto frame = take(f.prepare(request));
  CHECK(frame->placement.originalExtent == RasterExtent{6000, 8000});
  CHECK(frame->tile.extent() == RasterExtent{540, 720});
  CHECK(frame->tile.pixels().size() == 540 * 720 * 3);
  CHECK(frame->tile.budget() == f.root);
  CHECK(frame->tile.id().domain == f.images->domainId());
}

TEST_CASE("viewport pure limits reject invalid geometry and overlimit crop without truncation") {
  SourceFixture f;
  auto request = f.request();
  request.settings.mode = ImageViewportMode::ACTUAL_SIZE;
  request.viewport = {1921, 1080};
  request.geometry.units_per_cell = {1, 1};
  CHECK(imageViewportPlacement({3000, 4000}, request).error() == SourceError::PAGE_TOO_LARGE);
  request.viewport = {0, 1};
  CHECK(imageViewportPlacement({3000, 4000}, request).error() == SourceError::WOULD_BLOCK);
  request.viewport = {1, 1};
  request.anchor = ImageViewportAnchor{std::numeric_limits<double>::quiet_NaN(), 0};
  CHECK(imageViewportPlacement({3000, 4000}, request).error() == SourceError::INVALID_ARGUMENT);
  request.anchor.reset();
  request.settings.zoomPercent = 0;
  CHECK(imageViewportPlacement({3000, 4000}, request).error() == SourceError::INVALID_ARGUMENT);
}

TEST_CASE("source is cold affinity checked and zero viewport admits no work") {
  SourceFixture f;
  auto request = f.request();
  CHECK(f.input->metadataCalls == 0);
  CHECK(f.source->prepare(request).error() == SourceError::WRONG_THREAD);
  request.viewport = {0, 5};
  const auto before = f.root->usage();
  CHECK(f.prepare(request).error() == SourceError::WOULD_BLOCK);
  CHECK(f.input->metadataCalls == 0);
  CHECK(f.root->usage().bytes == before.bytes);
}

TEST_CASE("source validates tile root domain extent revision and backing metadata") {
  SourceFixture f;
  auto request = f.request();
  for (auto fault : {Fault::WRONG_DOMAIN, Fault::WRONG_ROOT, Fault::WRONG_EXTENT}) {
    f.input->fault = fault;
    const auto before = f.root->usage().bytes;
    CHECK(f.prepare(request).error() == SourceError::INVALID_REPLY);
    CHECK(f.root->usage().bytes == before);
  }
  f.input->fault = Fault::WRONG_REVISION;
  CHECK(f.prepare(request).error() == SourceError::REVISION_CHANGED);
  f.input->fault = Fault::CHANGED_METADATA;
  f.input->metadataCalls = 0;
  CHECK(f.prepare(request).error() == SourceError::REVISION_CHANGED);
  f.input->fault = Fault::NONE;
  request.revision = 2;
  CHECK(f.prepare(request).error() == SourceError::REVISION_CHANGED);
}

TEST_CASE("owning viewport frame and aliases survive source and context closure") {
  SourceFixture f;
  auto frame = take(f.prepare(f.request()));
  auto tile = frame->tile;
  const auto withFrame = f.root->usage().bytes;
  f.source.reset();
  f.input.reset();
  f.images->close();
  f.images.reset();
  CHECK(tile.valid());
  CHECK(tile.budget() == f.root);
  frame.reset();
  CHECK(f.root->usage().bytes < withFrame);
  CHECK(f.root->usage().bytes > SourceBudget::ROOT_METADATA_BYTES);
  tile = {};
  CHECK(f.root->usage().bytes == SourceBudget::ROOT_METADATA_BYTES);
}

TEST_CASE("provider errors and allocation exceptions roll back and release permit") {
  SourceFixture f;
  auto request = f.request();
  const auto before = f.root->usage().bytes;
  for (auto fault : {Fault::FAILED, Fault::ALLOCATION, Fault::EXCEPTION}) {
    f.input->fault = fault;
    auto result = f.prepare(request);
    REQUIRE_FALSE(result);
    CHECK(f.root->usage().bytes == before);
    CHECK(f.root->usage().work == 0);
    CHECK(f.root->usage().pages == 0);
  }
  f.input->fault = Fault::NONE;
  CHECK(f.prepare(request));
}

TEST_CASE("same-thread source reentry rejects before reserve and keeps outer permit") {
  SourceFixture f;
  const auto request = f.request();
  std::weak_ptr<ImageViewportSource> weak = f.source;
  bool called{};
  bool rejected{};
  bool unchanged{};
  f.input->metadataHook = [&] {
    if (called)
      return;
    called = true;
    const auto usage = f.root->usage();
    const auto epoch = f.root->capacityEpoch();
    const auto nested = weak.lock()->prepare(request);
    rejected = !nested && nested.error() == SourceError::WOULD_BLOCK;
    unchanged =
      usage.bytes == f.root->usage().bytes && usage.work == f.root->usage().work && epoch == f.root->capacityEpoch();
  };
  CHECK(f.prepare(request));
  CHECK(called);
  CHECK(rejected);
  CHECK(unchanged);
  CHECK(f.input->maxActive == 1);
}

TEST_CASE("cancelled permit waiter never clears active provider ownership") {
  SourceFixture f;
  const auto request = f.request();
  std::mutex mutex;
  std::condition_variable ready;
  bool entered{}, release{};
  f.input->metadataHook = [&] {
    if (f.input->metadataCalls != 1)
      return;
    std::unique_lock lock(mutex);
    entered = true;
    ready.notify_all();
    (void)ready.wait_for(lock, 4s, [&] {
      return release;
    });
  };
  auto first = std::async(std::launch::async, [s = f.source, request] {
    return s->prepare(request);
  });
  {
    std::unique_lock lock(mutex);
    REQUIRE(ready.wait_for(lock, 1s, [&] {
      return entered;
    }));
  }
  std::stop_source stop;
  auto waiter = std::async(std::launch::async, [s = f.source, request, token = stop.get_token()] {
    return s->prepare(request, token);
  });
  const auto admittedDeadline = std::chrono::steady_clock::now() + 1s;
  while (f.root->usage().work < 2 && std::chrono::steady_clock::now() < admittedDeadline) {
    std::this_thread::yield();
  }
  CHECK(f.root->usage().work == 2);
  stop.request_stop();
  CHECK(waiter.wait_for(300ms) == std::future_status::ready);
  auto cancelled = waiter.get();
  REQUIRE_FALSE(cancelled);
  CHECK(cancelled.error() == SourceError::CANCELLED);
  CHECK(f.input->metadataCalls == 1);
  CHECK(f.root->usage().pages == 0);
  {
    std::lock_guard lock(mutex);
    release = true;
  }
  ready.notify_all();
  CHECK(first.get());
  CHECK(f.prepare(request));
  CHECK(f.input->maxActive == 1);
}

TEST_CASE("distinct workers serialize provider callbacks without locking user code") {
  SourceFixture f;
  auto request = f.request();
  f.input->metadataHook = [root = f.root] {
    auto credit = take(root->reserve({128, 0, 0, 0}));
    std::this_thread::sleep_for(2ms);
  };
  auto first = std::async(std::launch::async, [s = f.source, request] {
    return s->prepare(request);
  });
  auto second = std::async(std::launch::async, [s = f.source, request] {
    return s->prepare(request);
  });
  CHECK(first.get());
  CHECK(second.get());
  CHECK(f.input->maxActive == 1);
  CHECK(f.root->usage().work == 0);
}

TEST_CASE("invalid viewport intent rejects before metadata and pixel allocation") {
  SourceFixture f;
  auto request = f.request();
  const auto baseline = f.root->usage().bytes;
  request.settings.zoomPercent = 0;
  CHECK(f.prepare(request).error() == SourceError::INVALID_ARGUMENT);
  request = f.request();
  request.anchor = ImageViewportAnchor{std::numeric_limits<double>::infinity(), 0};
  CHECK(f.prepare(request).error() == SourceError::INVALID_ARGUMENT);
  request = f.request();
  request.viewport = {std::numeric_limits<std::int32_t>::max(), 1};
  request.geometry.units_per_cell = {2, 1};
  CHECK(f.prepare(request).error() == SourceError::PAGE_TOO_LARGE);
  CHECK(f.input->metadataCalls == 0);
  CHECK(f.root->usage().bytes == baseline);
}

TEST_CASE("old and pending image owners share one cap and failed admission preserves old tile") {
  SourceFixture f;
  auto first = take(f.prepare(f.request()));
  const auto available = f.root->options().maxBytes - f.root->usage().bytes;
  auto pressure = take(f.root->reserve({available, 0, 0, 0}));
  const auto metadata = f.input->metadataCalls.load();
  CHECK(f.prepare(f.request()).error() == SourceError::WOULD_BLOCK);
  CHECK(f.input->metadataCalls == metadata);
  CHECK(first->tile.pixels().front() == 64);
  pressure = {};
  auto second = take(f.prepare(f.request()));
  CHECK(f.root->usage().pages == 2);
  CHECK(f.images->usage().resources == 2);
  auto alias = first->tile;
  first.reset();
  CHECK(f.root->usage().pages == 1);
  CHECK(f.images->usage().resources == 2);
  alias = {};
  CHECK(f.images->usage().resources == 1);
  second.reset();
  CHECK(f.root->usage().pages == 0);
}

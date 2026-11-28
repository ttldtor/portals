// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/raster.hpp>

#include <atomic>
#include <cstring>
#include <limits>
#include <mutex>
#include <new>
#include <utility>

namespace portals {
namespace detail {
struct RasterDomain {
  RasterDomain(RasterOptions limits, std::uint64_t identity) noexcept : options(limits), id(identity) {
    usage.metadata_bytes = sizeof(RasterDomain);
  }

  RasterOptions options;
  std::uint64_t id;
  mutable std::mutex mutex;
  RasterUsage usage;
  std::uint64_t next_resource{1};
  bool closed{};
};

struct RasterStorage {
  RasterStorage(std::shared_ptr<RasterDomain> owner, RasterExtent dimensions, std::size_t row_bytes,
                std::size_t byte_count, RasterResourceId identity, std::unique_ptr<std::uint8_t[]> data) noexcept
      : domain(std::move(owner)), extent(dimensions), stride(row_bytes), size(byte_count), id(identity),
        pixels(std::move(data)) {
  }

  ~RasterStorage() {
    // Free pixels before publishing their capacity as available to another allocation.
    pixels.reset();

    std::lock_guard lock(domain->mutex);

    domain->usage.resident_bytes -= size;
    domain->usage.metadata_bytes -= sizeof(RasterStorage);
    --domain->usage.resources;
  }

  std::shared_ptr<RasterDomain> domain;
  RasterExtent extent;
  std::size_t stride;
  std::size_t size;
  RasterResourceId id;
  std::unique_ptr<std::uint8_t[]> pixels;
};
} // namespace detail

namespace {
constexpr std::size_t RGB_CHANNELS = 3;
std::atomic<std::uint64_t> next_domain{1};

struct RasterLayout {
  std::size_t row_bytes;
  std::size_t pixels;
  std::size_t bytes;
};

RasterError failure(RasterErrorKind kind, RasterErrorPhase phase, RasterResourceId id = {}) noexcept {
  return {kind, phase, id};
}

bool multiply(std::size_t left, std::size_t right, std::size_t &result) noexcept {
  if (right != 0 && left > std::numeric_limits<std::size_t>::max() / right) {
    return false;
  }

  result = left * right;

  return true;
}

std::expected<RasterLayout, RasterError> layoutFor(RasterExtent extent, RasterResourceId id) noexcept {
  if (extent.width <= 0 || extent.height <= 0) {
    return std::unexpected(failure(RasterErrorKind::INVALID_GEOMETRY, RasterErrorPhase::VALIDATE, id));
  }

  const auto width = static_cast<std::size_t>(extent.width);
  const auto height = static_cast<std::size_t>(extent.height);
  RasterLayout layout{};

  if (!multiply(width, RGB_CHANNELS, layout.row_bytes) || !multiply(width, height, layout.pixels) ||
      !multiply(layout.row_bytes, height, layout.bytes)) {
    return std::unexpected(failure(RasterErrorKind::INVALID_GEOMETRY, RasterErrorPhase::VALIDATE, id));
  }

  return layout;
}

std::expected<std::uint64_t, RasterError> issueDomainId() noexcept {
  auto candidate = next_domain.load(std::memory_order_relaxed);

  for (;;) {
    if (candidate == 0) {
      return std::unexpected(failure(RasterErrorKind::IDENTITY_EXHAUSTED, RasterErrorPhase::ADMIT));
    }

    const auto successor = candidate == std::numeric_limits<std::uint64_t>::max() ? 0 : candidate + 1;

    if (next_domain.compare_exchange_weak(candidate, successor, std::memory_order_relaxed)) {
      return candidate;
    }
  }
}

// Reservation lifetime covers every allocation failure, including shared-owner metadata.
class Reservation {
public:
  Reservation(detail::RasterDomain &owner, std::size_t bytes) noexcept : domain_(owner), bytes_(bytes) {
  }

  ~Reservation() {
    if (active_) {
      std::lock_guard lock(domain_.mutex);

      domain_.usage.resident_bytes -= bytes_;
      domain_.usage.metadata_bytes -= sizeof(detail::RasterStorage);
      --domain_.usage.resources;
    }
  }

  void commit() noexcept {
    active_ = false;
  }

private:
  detail::RasterDomain &domain_;
  std::size_t bytes_;
  bool active_{true};
};

std::expected<RasterResourceId, RasterError> reserve(detail::RasterDomain &domain, const RasterLayout &layout) {
  const RasterResourceId domain_id{domain.id, 0};
  std::lock_guard lock(domain.mutex);

  if (domain.closed) {
    return std::unexpected(failure(RasterErrorKind::CLOSED, RasterErrorPhase::ADMIT, domain_id));
  }

  const auto &options = domain.options;

  if (layout.pixels > options.max_pixels || layout.bytes > options.max_resource_bytes ||
      layout.bytes > options.max_resident_bytes - domain.usage.resident_bytes ||
      sizeof(detail::RasterStorage) > options.max_metadata_bytes - domain.usage.metadata_bytes) {
    return std::unexpected(failure(RasterErrorKind::RESOURCE_LIMIT, RasterErrorPhase::ADMIT, domain_id));
  }

  if (layout.bytes > options.max_copy_work) {
    return std::unexpected(failure(RasterErrorKind::WORK_LIMIT, RasterErrorPhase::ADMIT, domain_id));
  }

  if (domain.next_resource == 0) {
    return std::unexpected(failure(RasterErrorKind::IDENTITY_EXHAUSTED, RasterErrorPhase::ADMIT, domain_id));
  }

  const RasterResourceId id{domain.id, domain.next_resource};

  domain.next_resource =
    domain.next_resource == std::numeric_limits<std::uint64_t>::max() ? 0 : domain.next_resource + 1;
  domain.usage.resident_bytes += layout.bytes;
  domain.usage.metadata_bytes += sizeof(detail::RasterStorage);
  ++domain.usage.resources;

  return id;
}

std::expected<std::shared_ptr<detail::RasterStorage>, RasterError>
allocateStorage(const std::shared_ptr<detail::RasterDomain> &domain, RasterExtent extent, const RasterLayout &layout,
                bool initialize) {
  auto identity = reserve(*domain, layout);

  if (!identity) {
    return std::unexpected(identity.error());
  }

  Reservation reservation(*domain, layout.bytes);

  try {
    // The array has no spare capacity. Copy input needs no redundant zeroing pass.
    auto pixels =
      std::unique_ptr<std::uint8_t[]>(initialize ? new std::uint8_t[layout.bytes]() : new std::uint8_t[layout.bytes]);
    auto storage = std::make_shared<detail::RasterStorage>(domain, extent, layout.row_bytes, layout.bytes, *identity,
                                                           std::move(pixels));

    reservation.commit();

    return storage;
  } catch (const std::bad_alloc &) {
    return std::unexpected(failure(RasterErrorKind::ALLOCATION_FAILURE, RasterErrorPhase::ADMIT, *identity));
  }
}
} // namespace

RasterImage::RasterImage(std::shared_ptr<const detail::RasterStorage> storage) noexcept : storage_(std::move(storage)) {
}

std::span<const std::uint8_t> RasterImage::pixels() const noexcept {
  return storage_ ? std::span<const std::uint8_t>(storage_->pixels.get(), storage_->size)
                  : std::span<const std::uint8_t>{};
}

RasterExtent RasterImage::extent() const noexcept {
  return storage_ ? storage_->extent : RasterExtent{};
}

std::size_t RasterImage::stride() const noexcept {
  return storage_ ? storage_->stride : 0;
}

RasterResourceId RasterImage::id() const noexcept {
  return storage_ ? storage_->id : RasterResourceId{};
}

bool RasterImage::valid() const noexcept {
  return static_cast<bool>(storage_);
}

WritableRaster::WritableRaster(std::shared_ptr<detail::RasterStorage> storage) noexcept : storage_(std::move(storage)) {
}

std::span<std::uint8_t> WritableRaster::pixels() noexcept {
  return storage_ ? std::span<std::uint8_t>(storage_->pixels.get(), storage_->size) : std::span<std::uint8_t>{};
}

RasterExtent WritableRaster::extent() const noexcept {
  return storage_ ? storage_->extent : RasterExtent{};
}

std::size_t WritableRaster::stride() const noexcept {
  return storage_ ? storage_->stride : 0;
}

bool WritableRaster::valid() const noexcept {
  return static_cast<bool>(storage_);
}

std::expected<RasterImage, RasterError> WritableRaster::seal() && {
  if (!storage_) {
    return std::unexpected(failure(RasterErrorKind::INVALID_ARGUMENT, RasterErrorPhase::VALIDATE));
  }

  std::lock_guard lock(storage_->domain->mutex);

  if (storage_->domain->closed) {
    return std::unexpected(failure(RasterErrorKind::CLOSED, RasterErrorPhase::ADMIT, storage_->id));
  }

  return RasterImage(std::move(storage_));
}

RasterContext::RasterContext(std::shared_ptr<detail::RasterDomain> domain) noexcept : domain_(std::move(domain)) {
}

RasterContext::RasterContext(RasterContext &&other) noexcept : domain_(std::move(other.domain_)) {
}

RasterContext &RasterContext::operator=(RasterContext &&other) noexcept {
  if (this != &other) {
    close();
    domain_ = std::move(other.domain_);
  }

  return *this;
}

RasterContext::~RasterContext() {
  close();
}

std::expected<RasterContext, RasterError> RasterContext::create(RasterOptions options) {
  if (options.max_pixels == 0 || options.max_resource_bytes == 0 || options.max_resident_bytes == 0 ||
      options.max_metadata_bytes == 0 || options.max_copy_work == 0) {
    return std::unexpected(failure(RasterErrorKind::INVALID_ARGUMENT, RasterErrorPhase::VALIDATE));
  }

  if (sizeof(detail::RasterDomain) > options.max_metadata_bytes) {
    return std::unexpected(failure(RasterErrorKind::RESOURCE_LIMIT, RasterErrorPhase::ADMIT));
  }

  auto identity = issueDomainId();

  if (!identity) {
    return std::unexpected(identity.error());
  }

  try {
    return RasterContext(std::make_shared<detail::RasterDomain>(options, *identity));
  } catch (const std::bad_alloc &) {
    return std::unexpected(failure(RasterErrorKind::ALLOCATION_FAILURE, RasterErrorPhase::ADMIT, {*identity, 0}));
  }
}

std::expected<WritableRaster, RasterError> RasterContext::makeBuffer(RasterExtent extent) const {
  if (!domain_) {
    return std::unexpected(failure(RasterErrorKind::CLOSED, RasterErrorPhase::ADMIT));
  }

  auto layout = layoutFor(extent, {domain_->id, 0});

  if (!layout) {
    return std::unexpected(layout.error());
  }

  auto storage = allocateStorage(domain_, extent, *layout, true);

  if (!storage) {
    return std::unexpected(storage.error());
  }

  return WritableRaster(std::move(*storage));
}

std::expected<RasterImage, RasterError> RasterContext::copyRgb(Rgb24View view) const {
  if (!domain_) {
    return std::unexpected(failure(RasterErrorKind::CLOSED, RasterErrorPhase::ADMIT));
  }

  const RasterResourceId domain_id{domain_->id, 0};
  auto layout = layoutFor(view.extent, domain_id);

  if (!layout) {
    return std::unexpected(layout.error());
  }

  std::size_t preceding_rows{};

  if (view.stride < layout->row_bytes ||
      !multiply(static_cast<std::size_t>(view.extent.height - 1), view.stride, preceding_rows) ||
      preceding_rows > std::numeric_limits<std::size_t>::max() - layout->row_bytes) {
    return std::unexpected(failure(RasterErrorKind::INVALID_GEOMETRY, RasterErrorPhase::VALIDATE, domain_id));
  }

  if (view.bytes.size() < preceding_rows + layout->row_bytes) {
    return std::unexpected(failure(RasterErrorKind::INVALID_ARGUMENT, RasterErrorPhase::VALIDATE, domain_id));
  }

  auto storage = allocateStorage(domain_, view.extent, *layout, false);

  if (!storage) {
    return std::unexpected(storage.error());
  }

  for (std::size_t row = 0; row < static_cast<std::size_t>(view.extent.height); ++row) {
    std::memcpy((*storage)->pixels.get() + row * layout->row_bytes, view.bytes.data() + row * view.stride,
                layout->row_bytes);
  }

  // Admission is the linearization point: an already accepted synchronous copy may finish
  // after close. It retains no mutable external aliases and does not need another admission.
  return RasterImage(std::move(*storage));
}

void RasterContext::close() noexcept {
  if (domain_) {
    std::lock_guard lock(domain_->mutex);

    domain_->closed = true;
  }
}

RasterUsage RasterContext::usage() const noexcept {
  if (!domain_) {
    return {};
  }

  std::lock_guard lock(domain_->mutex);

  return domain_->usage;
}

std::uint64_t RasterContext::domainId() const noexcept {
  return domain_ ? domain_->id : 0;
}
} // namespace portals

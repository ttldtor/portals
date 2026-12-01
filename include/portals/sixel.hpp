// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#pragma once

#include <portals/scene_writer.hpp>

namespace portals {
/** @brief Bounds for one screen-origin SIXEL image, in terminal graphics pixels. */
struct SixelRendererOptions {
  /** @brief Maximum DCS extent in 1..65535 units, including transparent prefix from the screen origin. */
  CanvasPixelSize max_encoded_extent{1920, 1080};
  /** @brief Preferred work reservation in 1..4096 units; 1 retains exact per-call admission.
   * Larger values reduce accounting overhead for sequential use of one preparation.
   * Live unused credits temporarily reduce that preparation's shared availability;
   * they are returned before encoded allocation and on every provider exit.
   * Cancellation is still checked at most 4096 logical work units apart.
   */
  std::size_t work_reservation_units{1};
  /** @brief Optional single-pass staging block size in bytes; 0 retains two-pass encoding.
   * Positive values up to 1 MiB enable at most 64 temporary scratch blocks.
   * Scratch, encoded, metadata, allocation and work limits remain independent;
   * final exact encoded storage is admitted while staging is still charged.
   * All staging is released before return, including on failure or cancellation.
   */
  std::size_t staging_chunk_bytes{};
};

/** @brief Create an optional RGB332 SIXEL provider without terminal I/O or detection.
 * @param qualifiedProfile Explicit host qualification, including nonzero identity/revision
 * and the writer's three required erase/padding guarantees plus screen_origin=true.
 * Identity does not detect a host; the output owner must establish the qualified screen-origin mode.
 * @param options Encoded extent, work reservation and optional staging bounds; preparation services separately bound
 * memory, encoded bytes and work. Large/high-entropy images can exceed their default work cap.
 * @return Shared, concurrently usable renderer, or INVALID_ARGUMENT, UNSUPPORTED_PROFILE
 * or ALLOCATION_FAILURE. No terminal state changes on success or failure.
 * @note Each call uses nearest-neighbor scaling and a complete fixed RGB332 palette.
 * Payloads contain DCS/SIXEL only. They preserve final clipping with a transparent
 * prefix from the screen origin and paint every visible pixel opaquely; no cursor or erase commands occur.
 * The caller retains its immutable resource throughout preparation. No encoder cache or
 * mutable per-call state is retained by the provider; scratch/payload leases use the supplied
 * RasterPreparation ledger. This component does not make a presentation/FPS guarantee.
 */
[[nodiscard]] std::expected<std::shared_ptr<RasterRenderer>, SceneWriterError>
createSixelRenderer(RasterWriterProfile qualifiedProfile, SixelRendererOptions options = {});
} // namespace portals

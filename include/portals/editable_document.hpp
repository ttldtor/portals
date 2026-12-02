// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#pragma once

#include <portals/document_source.hpp>
#include <portals/model_position.hpp>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>

namespace portals {
/** @brief Exact local document version; independent of the backing provider revision. */
struct EditableDocumentVersion {
  ModelResource resource;   ///< Logical identity and compatible-history lineage.
  std::uint64_t revision{}; ///< Nonzero monotonic local revision; not a save sequence.
  /** @param other Version to compare.
   * @return Equality of logical identity, lineage and revision.
   */
  bool operator==(const EditableDocumentVersion &other) const noexcept = default;
};

/** @brief View-independent UTF-8 byte selection, including offsets above 4 GiB. */
struct EditableDocumentSelection {
  std::uint64_t cursor{}; ///< Active byte-boundary end in the observed local version.
  std::uint64_t anchor{}; ///< Fixed byte-boundary end in the observed local version.
  /** @param other Selection to compare.
   * @return Equality of both byte offsets.
   */
  bool operator==(const EditableDocumentSelection &other) const noexcept = default;
};

/** @brief Owning scalar observation; retains neither the model nor its source pages. */
struct EditableDocumentObservation {
  EditableDocumentVersion version;            ///< Authoritative local identity, lineage and revision.
  std::uint64_t contentState{};               ///< Nonzero logical content token; independent of publication order.
  std::optional<std::uint64_t> byteExtent;    ///< Exact local extent, or unknown without scanning.
  EditableDocumentSelection selection;        ///< Selection belonging to this local version.
  bool canUndo{};                             ///< A retained history transition is available.
  bool canRedo{};                             ///< A retained forward history transition is available.
  bool dirty{};                               ///< Local content differs from its acknowledged baseline/savepoint.
  std::optional<DocumentError> sourceFailure; ///< Observed backing failure; local metadata remains authoritative.
};

/** @brief Bound for one worker read, never logical document size. */
struct EditableDocumentOptions {
  std::size_t maxReadBytes{64 * 1024}; ///< Positive maximum destination passed to one baseline read.
};

/** @brief Local editable-document owner and internally serialized read-only byte bridge.
 * Creation is cold and can run on any thread. observe(), metadata(), discoverExtent() and read()
 * are worker-only by caller contract; dispatch them through the existing worker executor.
 * This provider has no UI-thread identity: creation does not bind it to a thread.
 * Independent ByteDocumentSource instances may safely share this provider: its internal
 * gate serializes baseline operations and root capture. No mutable aliases escape.
 * Use budget() for every associated source/view descriptor so retained owners and pages
 * share one accounting root. Already returned DocumentBytePage pins own their exact bytes
 * independently of this model and remain valid after model destruction or source conflict.
 * A mutable baseline is qualified only by its existing observed provider token. In particular,
 * the stock file adapter's identity/extent/timestamps are not an OS snapshot: an overwrite
 * preserving that token may affect unread bytes. A detected mismatch never silently rebases
 * the local document. Physical writes and whole-document UTF-8 validation are not performed.
 */
class EditableDocument final : public ByteDocumentProvider {
public:
  /** @param baseline Shared existing byte provider; no metadata/read or file I/O is performed here.
   * Its mutable operations must be owned by this model; external wrappers must not bypass its gate.
   * @param budget Shared accounting root for the document, views and retained pages.
   * @param options Positive per-call read bound.
   * @return Cold owner or exact typed validation/admission/allocation failure.
   * Reserves implementation-owned capacities before allocation. The initial local version
   * is independent of the provider revision, which is captured on the first worker observation.
   */
  static std::expected<std::shared_ptr<EditableDocument>, DocumentError>
  create(std::shared_ptr<ByteDocumentProvider> baseline, std::shared_ptr<SourceBudget> budget,
         EditableDocumentOptions options = {});

  ~EditableDocument() override; ///< Release owned roots before returning their shared-root credit.

  /** @return Existing accounting root without I/O, allocation or a blocking lock. */
  std::shared_ptr<SourceBudget> budget() const noexcept;

  /** @param stop Cooperative cancellation, checked before and after baseline callbacks.
   * @return Authoritative local metadata, or a typed cancellation/operation failure.
   * Backing failure is included in sourceFailure while local revision/content/history/selection
   * remain observable. An observed backing-revision mismatch remains a conflict; an observation
   * never accepts a new baseline, rolls back a local publication or silently resets history.
   */
  std::expected<EditableDocumentObservation, DocumentError> observe(std::stop_token stop = {});

  /** @return Captured seekability without upgrading forward-only input; the local model is mutable.
   * No I/O, allocation or blocking lock is performed. Read sessions are not advertised.
   */
  ByteDocumentCapabilities capabilities() const noexcept override;

  /** @param root Shared accounting root to inspect.
   * @return Mandatory provider-owned retained bytes charged to this root, without I/O or a blocking lock.
   * Excludes ByteDocumentSource pages/work and optional storage counted by their respective owners.
   */
  std::size_t pinnedBudgetBytes(const SourceBudget &root) const noexcept override;

  /** @return Whether the baseline released optional storage without changing data or navigation.
   * Thread-safe and nonblocking; delegates the existing provider hook without taking the I/O gate.
   * Mandatory model/root credit and retained owning pages are not released by this operation.
   */
  bool tryReleaseOptionalStorage() noexcept override;

  /** @param stop Cooperative worker cancellation.
   * @return Current local revision/optional extent, or the exact backing/cancellation failure.
   * The returned revision belongs to this logical model, not to the underlying provider.
   */
  std::expected<ByteDocumentMetadata, DocumentError> metadata(std::stop_token stop) override;

  /** @param stop Cooperative worker cancellation, including optional source end discovery.
   * @return Local metadata with a proven extent when available, or exact typed failure.
   * A short or empty non-final source read does not prove a total. A source without discovery
   * support retains an unknown extent; no prefix scan or invented seek capability is added.
   */
  std::expected<ByteDocumentMetadata, DocumentError> discoverExtent(std::stop_token stop) override;

  /** @param command Required local revision and uint64 logical byte offset.
   * @param destination Borrowed writable window; at most options.maxReadBytes bytes are requested
   * from the baseline. No destination alias survives this call.
   * @param stop Cooperative worker cancellation, checked again after provider callbacks.
   * @return Initialized bounded prefix and explicit EOF, or an exact typed failure.
   * Offset overflow and malformed replies are rejected. Short non-final reads preserve unknown
   * extent. Calls through different views share the same baseline gate and revision qualification.
   */
  std::expected<ByteReadResult, DocumentError> read(const ByteReadCommand &command, std::span<std::byte> destination,
                                                    std::stop_token stop) override;

private:
  struct State;
  explicit EditableDocument(std::unique_ptr<State> state) noexcept;
  std::unique_ptr<State> state_;
};
} // namespace portals

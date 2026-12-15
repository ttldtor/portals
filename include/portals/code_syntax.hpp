// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#pragma once

#include <portals/code_language.hpp>
#include <portals/document_encoding.hpp>
#include <portals/document_source.hpp>
#include <portals/worker_storage.hpp>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string_view>
#include <utility>

namespace portals {

/** @brief Explicit lexical policy for one source artifact, independent of its viewport. */
struct CodeSyntaxOptions {
  const CodeLanguageProfile *language{};                          ///< Static profile returned by findCodeLanguage.
  DocumentDecoderOptions decoder{.hint = DocumentEncoding::UTF8}; ///< Codec, malformed-input and NUL policy.
  std::size_t lexerBytes{4 * 1024 * 1024}; ///< Requested vendor heap capacity, including allowances; not RSS.
  std::size_t projectionBytes{64 * 1024};  ///< Maximum original bytes in one projection request.
  std::uint64_t scratchBytes{4ULL * 1024 * 1024 * 1024}; ///< Aggregate physical scratch quota for this artifact.
};

/** @brief Theme-independent role over original encoded source bytes. */
struct CodeSyntaxRun {
  std::uint64_t sourceOffset{}; ///< Inclusive original byte start, distinct from canonical UTF-8 positions.
  std::uint64_t sourceLength{}; ///< Nonempty original byte count.
  std::string_view role;        ///< Static syntax.* role key, valid independently of the document's lifetime.
};

/** @brief Finite projection progress; output can resume at the next original byte. */
struct CodeSyntaxProjection {
  std::size_t produced{};           ///< Initialized qualified prefix of caller run storage.
  std::uint64_t nextSourceOffset{}; ///< First unprojected requested byte, or requested end.
  bool complete{};                  ///< Every requested byte was covered, including an omitted encoding BOM.
};

/** @brief Typed source/admission failure with an optional unchanged decoder diagnostic. */
struct CodeSyntaxFailure {
  DocumentError source; ///< Original source/native/budget failure; no generic error replaces its cause.
  std::optional<DocumentDecodeResult>
    decoding; ///< Exact rejected raw offset, length and decoder status, when applicable.

  /** @param error Original source category and optional native/admission details. */
  CodeSyntaxFailure(DocumentError error) : source(std::move(error)) {
  }

  /** @param error Original source failure. @param diagnostic Precise decoder rejection, if any. */
  CodeSyntaxFailure(DocumentError error, std::optional<DocumentDecodeResult> diagnostic)
      : source(std::move(error)), decoding(diagnostic) {
  }
};

/** @brief Worker-owned source-qualified syntax artifact with bounded resident workspace.
 * Creation delegates full-source qualification to the selected shared backend.
 * The generic backend completes its decoding/index and full lexical passes
 * without retaining a whole-source text copy. An artifact is returned only
 * after backend output, scratch flush and source revision sealing succeed.
 * The selected codec/profile and configured memory or scratch capacity may
 * reject an input with a typed failure; catalogue membership alone does not
 * promise a particular backend or grammar accuracy.
 *
 * Create, use and retire this heavy owner on workers. Store it as a
 * WorkerStorageValue in the host's BackgroundWorkerStorage; UI owners retain
 * only a WorkerStorageLease and finite prepared run windows. Destruction may
 * retire scratch file handles and belongs to a worker or final post-UI host
 * teardown. The factory starts no thread and creates no scheduler or UI task.
 */
class CodeSyntaxDocument final : public WorkerStorageValue {
public:
  /** @param source Strong existing source with known extent, seeking and read sessions.
   * @param options Static language and configurable bounded lexical/projection/scratch policy.
   * @param stop Source-job cancellation, independent of later viewport requests.
   * @return Fully sealed worker artifact or an original typed failure. Call on
   * a worker; no artifact or partial exact result escapes a failed creation.
   */
  static std::expected<std::unique_ptr<CodeSyntaxDocument>, CodeSyntaxFailure>
  create(std::shared_ptr<ByteDocumentSource> source, CodeSyntaxOptions options, std::stop_token stop = {});

  ~CodeSyntaxDocument() override; ///< Retire private scratch/cache storage on its owning worker.
  CodeSyntaxDocument(const CodeSyntaxDocument &) = delete;
  CodeSyntaxDocument &operator=(const CodeSyntaxDocument &) = delete;

  /** @return Borrowed captured metadata, valid while this worker owner lives; no I/O. */
  const DocumentMetadata &metadata() const noexcept;
  /** @return Selected process-lifetime static profile; no I/O. */
  const CodeLanguageProfile &language() const noexcept;
  /** @return Resolved encoding after the successful complete decoding pass; no I/O. */
  DocumentEncoding encoding() const noexcept;
  /** @return Own retained credited resident workspace capacity, including
   * wrapper/engine allowances and caches. Excludes independently accounted
   * shared source/provider ownership, disk extents and transient projections.
   * Take this allocation-free, no-I/O snapshot under exclusive worker ownership
   * between operations, for example before WorkerStorageBuild::commit().
   */
  std::size_t workspaceBytes() const noexcept;

  /** @param begin Inclusive original encoded byte position.
   * @param end Exclusive original byte position within the captured source extent.
   * @param output Finite caller-owned run storage, borrowed only during this call.
   * @param stop Independent projection cancellation; a fresh request can reuse the artifact.
   * @return Qualified progress after a fresh source batch seals, WOULD_BLOCK
   * for an overlapping exclusive projection, or an original typed failure.
   * A valid empty range returns zero runs without I/O or revision revalidation;
   * it does not certify a new source revision. Nonempty work is bounded by
   * projectionBytes and can resume when output fills. Omitted BOM bytes produce
   * no role run. On any failure discard the entire supplied output prefix,
   * which may have changed before a final seal failed. Publish only successful
   * results still matching the caller's source/profile/codec identity.
   */
  std::expected<CodeSyntaxProjection, CodeSyntaxFailure>
  project(std::uint64_t begin, std::uint64_t end, std::span<CodeSyntaxRun> output, std::stop_token stop = {}) const;

private:
  struct Impl;
  explicit CodeSyntaxDocument(std::unique_ptr<Impl> impl) noexcept;
  std::unique_ptr<Impl> impl_;
};

} // namespace portals

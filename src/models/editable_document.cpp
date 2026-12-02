// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/editable_document.hpp>

#include "editable_document_text.hpp"

#include <algorithm>
#include <iterator>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace portals {
namespace {
constexpr std::size_t ROOT_METADATA_BYTES = 4096;
constexpr std::size_t PROOF_METADATA_BYTES = 4096;
constexpr std::uint64_t INITIAL_REVISION = 1;
constexpr std::uint64_t INITIAL_CONTENT_STATE = 1;
constexpr auto MAX_OFFSET = std::numeric_limits<std::uint64_t>::max();

DocumentError failure(SourceError code) {
  return {code, {}, std::nullopt};
}

DocumentError proofFailure(DocumentError error, SourceBudgetUsage retained, SourceBudgetUsage active) {
  if (!error.budgetPeak) {
    return error;
  }

  const auto add = [](std::size_t a, std::size_t b) {
    return b > std::numeric_limits<std::size_t>::max() - a ? std::numeric_limits<std::size_t>::max() : a + b;
  };

  // Model and baseline pinned bytes are excluded by the nested retry contract.
  error.budgetPeak->bytes = add(error.budgetPeak->bytes, retained.bytes);
  error.budgetPeak->work = add(error.budgetPeak->work, active.work);

  return error;
}
} // namespace

struct EditableDocument::State {
  struct PositionSlot {
    SourceStamp session;
    std::uint64_t sequence{};
    ModelPosition origin;
    std::optional<detail::EditableTextScanner> scanner;
  };

  static_assert(std::is_nothrow_move_constructible_v<PositionSlot> && std::is_nothrow_move_assignable_v<PositionSlot>);

  // Credit is destroyed last, after all implementation-owned storage and baseline handles.
  SourceCredit credit;
  std::shared_ptr<SourceBudget> budget;
  std::shared_ptr<ByteDocumentProvider> baseline;
  EditableDocumentOptions options;
  ByteDocumentCapabilities capabilities;
  ModelResource resource;
  std::mutex gate;
  std::optional<ByteDocumentMetadata> captured;
  std::optional<std::uint64_t> byteExtent;
  std::optional<DocumentError> conflict;
  std::optional<detail::EditableTextCheckpoint> checkpoint;
  std::mutex resolverGate;
  std::vector<PositionSlot> positions;

  State(SourceCredit reservation, std::shared_ptr<SourceBudget> root, std::shared_ptr<ByteDocumentProvider> provider,
        EditableDocumentOptions bounds, ModelResource identity)
      : credit(std::move(reservation)), budget(std::move(root)), baseline(std::move(provider)), options(bounds),
        capabilities{baseline->capabilities().seekable, false, false}, resource(identity),
        positions(bounds.maxPositionProofs) {
  }

  std::expected<ByteDocumentMetadata, DocumentError> inspect(std::stop_token stop, bool discover = false) {
    if (stop.stop_requested()) {
      return std::unexpected(failure(SourceError::CANCELLED));
    }

    if (conflict) {
      return std::unexpected(*conflict);
    }

    try {
      auto observed = discover ? baseline->discoverExtent(stop) : baseline->metadata(stop);

      if (stop.stop_requested()) {
        return std::unexpected(failure(SourceError::CANCELLED));
      }

      if (!observed) {
        return std::unexpected(observed.error());
      }

      if (!observed->dataRevision) {
        return std::unexpected(failure(SourceError::INVALID_REPLY));
      }

      if (captured && (captured->dataRevision != observed->dataRevision ||
                       (byteExtent && observed->byteExtent && byteExtent != observed->byteExtent))) {
        // Metadata is an observed token, not physical snapshot isolation. Never rebase it silently.
        conflict = failure(SourceError::REVISION_CHANGED);

        return std::unexpected(*conflict);
      }

      if (!captured) {
        captured = *observed;
      }

      if (observed->byteExtent) {
        byteExtent = observed->byteExtent;
      }

      return ByteDocumentMetadata{INITIAL_REVISION, byteExtent};
    } catch (const std::bad_alloc &) {
      return std::unexpected(failure(SourceError::NO_MEMORY));
    } catch (...) {
      return std::unexpected(failure(SourceError::CALLBACK_FAILED));
    }
  }

  std::expected<ByteReadResult, DocumentError> read(const ByteReadCommand &command, std::span<std::byte> destination,
                                                    std::stop_token stop) {
    auto observed = inspect(stop);

    if (!observed) {
      return std::unexpected(observed.error());
    }

    if (byteExtent && command.offset > *byteExtent) {
      return std::unexpected(failure(SourceError::INVALID_ARGUMENT));
    }

    try {
      auto result = baseline->read({captured->dataRevision, command.offset}, destination, stop);

      if (stop.stop_requested()) {
        return std::unexpected(failure(SourceError::CANCELLED));
      }

      if (!result) {
        return std::unexpected(result.error());
      }

      if (result->bytesRead > destination.size()) {
        return std::unexpected(failure(SourceError::INVALID_REPLY));
      }

      if (!result->bytesRead && !result->finalEnd) {
        return std::unexpected(failure(SourceError::NO_PROGRESS));
      }

      const auto end = command.offset + result->bytesRead;

      // Validate the captured baseline again before the caller can publish these bytes.
      // A file token still cannot detect overwrites preserving all observed metadata.
      auto sealed = inspect(stop);

      if (!sealed) {
        return std::unexpected(sealed.error());
      }

      if (byteExtent && (end > *byteExtent || (result->finalEnd && end != *byteExtent))) {
        return std::unexpected(failure(SourceError::INVALID_REPLY));
      }

      if (result->finalEnd) {
        byteExtent = end;
      }

      return *result;
    } catch (const std::bad_alloc &) {
      return std::unexpected(failure(SourceError::NO_MEMORY));
    } catch (...) {
      return std::unexpected(failure(SourceError::CALLBACK_FAILED));
    }
  }

  // Caller owns resolverGate; retirement touches inline scalars only.
  void retirePositionIntent(const PositionRequest &request) noexcept {
    const auto position = request.bookmark.position();
    auto selected = std::ranges::find(positions, request.session, &PositionSlot::session);

    if (request.bookmark.resource() == resource && request.revision == INITIAL_REVISION &&
        position.kind == PositionKind::TEXT && selected != positions.end() && selected->sequence == request.sequence &&
        selected->origin.offset == position.offset && selected->origin.revision == position.revision) {
      *selected = PositionSlot{};
    }
  }

  // Caller owns the existing I/O gate. Both public owning work and inline resolver
  // continuations use this same Unicode engine; no session survives the operation.
  std::expected<EditableTextProofProgress, EditableTextProofError>
  advanceScanner(detail::EditableTextScanner &scanner, std::span<std::byte> window, SourceBudgetUsage retained,
                 SourceBudgetUsage active, std::stop_token stop) {
    const auto refuse = [](SourceError code) {
      return std::unexpected(EditableTextProofError{failure(code), {}, 0});
    };

    if (stop.stop_requested()) {
      return refuse(SourceError::CANCELLED);
    }

    if (scanner.version.resource != this->resource) {
      return refuse(SourceError::STALE_SOURCE);
    }

    if (scanner.version.revision != INITIAL_REVISION || scanner.policy != detail::EDITABLE_TEXT_POLICY) {
      return refuse(SourceError::REVISION_CHANGED);
    }

    auto observed = this->inspect(stop);

    if (!observed) {
      return std::unexpected(EditableTextProofError{proofFailure(observed.error(), retained, active), {}, 0});
    }

    if (scanner.error) {
      return std::unexpected(*scanner.error);
    }

    if (this->byteExtent && scanner.last > *this->byteExtent) {
      scanner.error = EditableTextProofError{failure(SourceError::INVALID_ARGUMENT), {}, scanner.last};
      scanner.phase = detail::EditableTextScanner::Phase::FAILED;

      return std::unexpected(*scanner.error);
    }

    EditableTextProofProgress progress;
    const bool search = scanner.phase == detail::EditableTextScanner::Phase::SEEK_RESET;

    if (scanner.phase == detail::EditableTextScanner::Phase::SCAN && this->byteExtent &&
        scanner.cursor == *this->byteExtent) {
      scanner.finishEnd();
    } else if (scanner.phase != detail::EditableTextScanner::Phase::READY) {
      const auto request = search ? scanner.reverseWindow(window.size())
                                  : std::pair{scanner.cursor, static_cast<std::size_t>(std::min<std::uint64_t>(
                                                                window.size(), MAX_OFFSET - scanner.cursor))};
      const auto [offset, count] = request;

      if (!count) {
        return refuse(SourceError::POSITION_EXHAUSTED);
      }

      auto read = this->read({INITIAL_REVISION, offset}, window.first(count), stop);

      if (!read) {
        auto error = proofFailure(read.error(), retained, active);

        return std::unexpected(EditableTextProofError{error, {}, offset});
      }

      // A reverse window can first discover EOF without returning any bytes. Reject the
      // exact requested range immediately; it must not become a zero-work PENDING reply.
      if (this->byteExtent && scanner.last > *this->byteExtent) {
        scanner.error = EditableTextProofError{failure(SourceError::INVALID_ARGUMENT), {}, scanner.last};
        scanner.phase = detail::EditableTextScanner::Phase::FAILED;

        return std::unexpected(*scanner.error);
      }

      progress.bytesRead = read->bytesRead;

      const auto bytes = std::span<const std::byte>(window.first(read->bytesRead));

      if (search) {
        progress.bytesProcessed = scanner.seekReset(bytes, offset);
      } else {
        progress.bytesProcessed = scanner.consume(bytes);

        if (read->finalEnd || (this->byteExtent && scanner.cursor == *this->byteExtent)) {
          scanner.finishEnd();
        }
      }
    }

    if (scanner.error) {
      return std::unexpected(*scanner.error);
    }

    if (scanner.phase != detail::EditableTextScanner::Phase::SEEK_RESET && !scanner.scalarSize &&
        (!this->checkpoint || scanner.cursor > this->checkpoint->cursor)) {
      this->checkpoint = scanner.checkpoint();
    }

    if (scanner.phase == detail::EditableTextScanner::Phase::READY) {
      progress.state = EditableTextProofState::READY;
    }

    progress.examinedBytes = scanner.examined;

    return progress;
  }
};

EditableDocument::EditableDocument(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {
}

EditableDocument::~EditableDocument() = default;

std::expected<std::shared_ptr<EditableDocument>, DocumentError>
EditableDocument::create(std::shared_ptr<ByteDocumentProvider> baseline, std::shared_ptr<SourceBudget> budget,
                         EditableDocumentOptions options) {
  static_assert(sizeof(State) + sizeof(EditableDocument) < ROOT_METADATA_BYTES / 2);

  if (!baseline || !budget || !options.maxReadBytes || !options.maxPositionProofs ||
      options.maxPositionProofs >
        (std::numeric_limits<std::size_t>::max() - ROOT_METADATA_BYTES) / sizeof(State::PositionSlot)) {
    return std::unexpected(failure(SourceError::INVALID_ARGUMENT));
  }

  const SourceBudgetUsage demand{ROOT_METADATA_BYTES + options.maxPositionProofs * sizeof(State::PositionSlot), 0, 0,
                                 0};
  auto credit = budget->reserve(demand);

  if (!credit) {
    auto error = failure(credit.error());

    error.budgetDemand = demand;
    error.budgetPeak = demand;

    return std::unexpected(error);
  }

  auto resource = ModelResource::create();

  if (!resource) {
    return std::unexpected(failure(resource.error()));
  }

  try {
    auto state = std::make_unique<State>(std::move(*credit), budget, std::move(baseline), options, *resource);

    return std::shared_ptr<EditableDocument>(new EditableDocument(std::move(state)));
  } catch (const std::bad_alloc &) {
    return std::unexpected(failure(SourceError::NO_MEMORY));
  } catch (const std::length_error &) {
    return std::unexpected(failure(SourceError::NO_MEMORY));
  }
}

std::shared_ptr<SourceBudget> EditableDocument::budget() const noexcept {
  return state_->budget;
}

std::expected<EditableDocumentObservation, DocumentError> EditableDocument::observe(std::stop_token stop) {
  if (stop.stop_requested()) {
    return std::unexpected(failure(SourceError::CANCELLED));
  }

  std::lock_guard lock(state_->gate);
  auto observed = state_->inspect(stop);

  if (!observed && observed.error().code == SourceError::CANCELLED) {
    return std::unexpected(observed.error());
  }

  EditableDocumentObservation result;

  result.version = {state_->resource, INITIAL_REVISION};
  result.contentState = INITIAL_CONTENT_STATE;
  result.byteExtent = state_->byteExtent;

  if (!observed) {
    result.sourceFailure = observed.error();
  }

  return result;
}

ByteDocumentCapabilities EditableDocument::capabilities() const noexcept {
  return state_->capabilities;
}

std::size_t EditableDocument::pinnedBudgetBytes(const SourceBudget &root) const noexcept {
  const auto baseline = state_->baseline->pinnedBudgetBytes(root);
  const auto owned = state_->budget.get() == &root ? state_->credit.usage().bytes : 0;

  if (baseline > std::numeric_limits<std::size_t>::max() - owned) {
    return std::numeric_limits<std::size_t>::max();
  }

  return baseline + owned;
}

bool EditableDocument::tryReleaseOptionalStorage() noexcept {
  // Resolver continuations are precredited scalar state. All transient windows/credits
  // are destroyed on their worker call, so this UI hook has no model owner to retire.
  return state_->baseline->tryReleaseOptionalStorage();
}

std::expected<ByteDocumentMetadata, DocumentError> EditableDocument::metadata(std::stop_token stop) {
  if (stop.stop_requested()) {
    return std::unexpected(failure(SourceError::CANCELLED));
  }

  std::lock_guard lock(state_->gate);

  return state_->inspect(stop);
}

std::expected<ByteDocumentMetadata, DocumentError> EditableDocument::discoverExtent(std::stop_token stop) {
  if (stop.stop_requested()) {
    return std::unexpected(failure(SourceError::CANCELLED));
  }

  std::lock_guard lock(state_->gate);

  return state_->inspect(stop, true);
}

std::expected<ByteReadResult, DocumentError>
EditableDocument::read(const ByteReadCommand &command, std::span<std::byte> destination, std::stop_token stop) {
  if (!command.dataRevision || destination.empty()) {
    return std::unexpected(failure(SourceError::INVALID_ARGUMENT));
  }

  if (command.dataRevision != INITIAL_REVISION) {
    return std::unexpected(failure(SourceError::REVISION_CHANGED));
  }

  const auto bounded = destination.first(std::min(destination.size(), state_->options.maxReadBytes));

  if (bounded.size() > MAX_OFFSET - command.offset) {
    return std::unexpected(failure(SourceError::POSITION_EXHAUSTED));
  }

  if (stop.stop_requested()) {
    return std::unexpected(failure(SourceError::CANCELLED));
  }

  std::lock_guard lock(state_->gate);

  return state_->read(command, bounded, stop);
}

std::expected<EditableTextProof, EditableTextProofError>
EditableDocument::beginTextProof(EditableDocumentVersion version, std::uint64_t first, std::uint64_t last,
                                 EditableTextProofOptions options, std::stop_token stop) const {
  const auto refuse = [](SourceError code) {
    return std::unexpected(EditableTextProofError{failure(code), {}, 0});
  };

  if (stop.stop_requested()) {
    return refuse(SourceError::CANCELLED);
  }

  if (first > last || !options.maxStepBytes || !options.maxClusterBytes) {
    return refuse(SourceError::INVALID_ARGUMENT);
  }

  std::lock_guard lock(state_->gate);

  if (version.resource != state_->resource) {
    return refuse(SourceError::STALE_SOURCE);
  }

  if (version.revision != INITIAL_REVISION) {
    return refuse(SourceError::REVISION_CHANGED);
  }

  if (!state_->capabilities.seekable) {
    // A cold wrapper does not own replay pins for a consumed forward-only stream.
    return refuse(SourceError::UNSUPPORTED);
  }

  auto observed = state_->inspect(stop);

  if (!observed) {
    return std::unexpected(EditableTextProofError{observed.error(), {}, 0});
  }

  if (state_->byteExtent && last > *state_->byteExtent) {
    return refuse(SourceError::INVALID_ARGUMENT);
  }

  const auto capacity = std::min(options.maxStepBytes, state_->options.maxReadBytes);

  if (capacity > std::numeric_limits<std::size_t>::max() - PROOF_METADATA_BYTES) {
    return refuse(SourceError::INVALID_ARGUMENT);
  }

  const SourceBudgetUsage demand{PROOF_METADATA_BYTES + capacity, 0, 1, 0};
  auto credit = state_->budget->reserve(demand);

  if (!credit) {
    auto error = failure(credit.error());

    error.budgetDemand = demand;
    error.budgetPeak = demand;

    return std::unexpected(EditableTextProofError{error, {}, 0});
  }

  auto work = credit->split({0, 0, 1, 0});

  if (!work) {
    return refuse(work.error());
  }

  try {
    static_assert(sizeof(EditableTextProof::State) < PROOF_METADATA_BYTES / 2);

    auto proof =
      std::make_unique<EditableTextProof::State>(std::move(*credit), std::move(*work), version, first, last, options,
                                                 capacity, state_->checkpoint ? &*state_->checkpoint : nullptr);

    return EditableTextProof(std::move(proof));
  } catch (const std::bad_alloc &) {
    return refuse(SourceError::NO_MEMORY);
  }
}

std::expected<EditableTextProofProgress, EditableTextProofError>
EditableDocument::advanceTextProof(EditableTextProof &proof, std::stop_token stop) const {
  if (stop.stop_requested()) {
    return std::unexpected(EditableTextProofError{failure(SourceError::CANCELLED), {}, 0});
  }

  if (!proof.state_) {
    return std::unexpected(EditableTextProofError{failure(SourceError::INVALID_ARGUMENT), {}, 0});
  }

  std::lock_guard lock(state_->gate);
  auto &owner = *proof.state_;
  auto result = state_->advanceScanner(owner.scanner, {owner.window.get(), owner.capacity}, owner.credit.usage(),
                                       owner.work.usage(), stop);

  if (result && result->state == EditableTextProofState::READY) {
    owner.work = SourceCredit{};
  }

  return result;
}

std::expected<PositionReply, SourceError> EditableDocument::resolve(const PositionRequest &request,
                                                                    std::stop_token stop) const {
  if (stop.stop_requested()) {
    std::unique_lock resolverLock(state_->resolverGate, std::try_to_lock);

    if (resolverLock.owns_lock()) {
      state_->retirePositionIntent(request);
    }

    return std::unexpected(SourceError::CANCELLED);
  }

  const auto position = request.bookmark.position();
  PositionReply reply{request.bookmark.resource(), request.session, request.revision, request.sequence};
  std::lock_guard resolverLock(state_->resolverGate);

  if (stop.stop_requested()) {
    state_->retirePositionIntent(request);

    return std::unexpected(SourceError::CANCELLED);
  }

  auto selected = std::ranges::find(state_->positions, request.session, &State::PositionSlot::session);

  if (!request.session.instance || !request.session.epoch || !request.sequence || !request.revision) {
    return std::unexpected(SourceError::INVALID_ARGUMENT);
  }

  if (request.bookmark.resource() != state_->resource) {
    reply.state = PositionResolution::INCOMPATIBLE;

    return reply;
  }

  if (position.kind != PositionKind::TEXT) {
    reply.state = PositionResolution::UNSUPPORTED;

    return reply;
  }

  if (request.revision != INITIAL_REVISION || position.revision != INITIAL_REVISION) {
    reply.state = PositionResolution::UNAVAILABLE;

    return reply;
  }

  if (position.affinity != PositionAffinity::FORWARD && position.affinity != PositionAffinity::BACKWARD) {
    return std::unexpected(SourceError::INVALID_ARGUMENT);
  }

  if (!state_->capabilities.seekable) {
    return std::unexpected(SourceError::UNSUPPORTED);
  }

  bool restart = selected == state_->positions.end();

  if (!restart) {
    if (request.sequence < selected->sequence) {
      reply.state = PositionResolution::UNAVAILABLE;

      return reply;
    }

    if (selected->origin.offset != position.offset) {
      if (request.sequence == selected->sequence) {
        return std::unexpected(SourceError::INVALID_ARGUMENT);
      }

      restart = true;
    }

    restart = restart || !selected->scanner;
  } else {
    selected = std::ranges::find_if(state_->positions, [](const State::PositionSlot &candidate) {
      return !candidate.scanner;
    });

    if (selected == state_->positions.end()) {
      selected = std::ranges::find_if(state_->positions, [](const State::PositionSlot &candidate) {
        return candidate.scanner->phase == detail::EditableTextScanner::Phase::READY ||
               candidate.scanner->phase == detail::EditableTextScanner::Phase::FAILED;
      });
    }

    if (selected == state_->positions.end()) {
      // The protocol has no lifetime callback. LRU replacement discards cached progress
      // only; abandoned views cannot hold admission forever.
      selected = std::prev(state_->positions.end());
    }
  }

  SourceCredit workspace;
  std::unique_ptr<std::byte[]> window;
  std::size_t capacity{};

  if (restart || selected->scanner->phase != detail::EditableTextScanner::Phase::READY) {
    capacity = state_->options.maxReadBytes;

    if (capacity > std::numeric_limits<std::size_t>::max() - PROOF_METADATA_BYTES) {
      return std::unexpected(SourceError::INVALID_ARGUMENT);
    }

    auto credit = state_->budget->reserve({PROOF_METADATA_BYTES + capacity, 0, 1, 0});

    if (!credit) {
      return std::unexpected(credit.error());
    }

    workspace = std::move(*credit);

    try {
      window.reset(new std::byte[capacity]);
    } catch (const std::bad_alloc &) {
      return std::unexpected(SourceError::NO_MEMORY);
    }
  }

  // MRU order contains inline scalar state, never credits, windows, read sessions or stop tokens.
  std::rotate(state_->positions.begin(), selected, std::next(selected));

  auto &slot = state_->positions.front();
  std::lock_guard ioLock(state_->gate);

  if (restart) {
    slot.scanner.emplace(EditableDocumentVersion{state_->resource, INITIAL_REVISION}, position.offset, position.offset,
                         EditableTextProofOptions{state_->options.maxReadBytes, TextLimits{}.max_cluster_bytes},
                         state_->checkpoint ? &*state_->checkpoint : nullptr);
    slot.scanner->navigation = true;
  }

  slot.session = request.session;
  slot.sequence = request.sequence;
  slot.origin = position;

  auto progress =
    state_->advanceScanner(*slot.scanner, {window.get(), capacity}, workspace.usage(), workspace.usage(), stop);

  if (!progress) {
    const auto error = progress.error().textKind ? SourceError::INVALID_REPLY : progress.error().source.code;

    if (error != SourceError::WOULD_BLOCK) {
      slot = State::PositionSlot{};
    }

    return std::unexpected(error);
  }

  if (progress->state == EditableTextProofState::READY) {
    const auto &scanner = *slot.scanner;

    reply.position = position;
    reply.position.revision = INITIAL_REVISION;
    reply.state = scanner.nearest ? PositionResolution::NEAREST : PositionResolution::EXACT;

    if (scanner.nearest) {
      reply.position.offset =
        position.affinity == PositionAffinity::FORWARD ? scanner.nearestRight : scanner.nearestLeft;
    }
  }

  // The I/O gate, window and transient credit are released on this worker before return.
  return reply;
}
} // namespace portals

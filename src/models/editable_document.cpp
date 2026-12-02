// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/editable_document.hpp>

#include <algorithm>
#include <limits>
#include <mutex>
#include <utility>

namespace portals {
namespace {
constexpr std::size_t ROOT_METADATA_BYTES = 4096;
constexpr std::uint64_t INITIAL_REVISION = 1;
constexpr std::uint64_t INITIAL_CONTENT_STATE = 1;
constexpr auto MAX_OFFSET = std::numeric_limits<std::uint64_t>::max();

DocumentError failure(SourceError code) {
  return {code, {}, std::nullopt};
}

} // namespace

struct EditableDocument::State {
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

  State(SourceCredit reservation, std::shared_ptr<SourceBudget> root, std::shared_ptr<ByteDocumentProvider> provider,
        EditableDocumentOptions bounds, ModelResource identity)
      : credit(std::move(reservation)), budget(std::move(root)), baseline(std::move(provider)), options(bounds),
        capabilities{baseline->capabilities().seekable, false, false}, resource(identity) {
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
};

EditableDocument::EditableDocument(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {
}

EditableDocument::~EditableDocument() = default;

std::expected<std::shared_ptr<EditableDocument>, DocumentError>
EditableDocument::create(std::shared_ptr<ByteDocumentProvider> baseline, std::shared_ptr<SourceBudget> budget,
                         EditableDocumentOptions options) {
  static_assert(sizeof(State) + sizeof(EditableDocument) < ROOT_METADATA_BYTES / 2);

  if (!baseline || !budget || !options.maxReadBytes) {
    return std::unexpected(failure(SourceError::INVALID_ARGUMENT));
  }

  const SourceBudgetUsage demand{ROOT_METADATA_BYTES, 0, 0, 0};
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
  // The baseline hook is already nonblocking and worker-safe; never wait on the I/O gate here.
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
} // namespace portals

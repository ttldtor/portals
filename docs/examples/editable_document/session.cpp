// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include "workbench.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <limits>

namespace editableGuide {
namespace {
using namespace portals;

std::string describe(DocumentError error) {
  switch (error.code) {
  case SourceError::REVISION_CHANGED:
    return "The baseline changed. Local history is retained; Recover baseline explicitly accepts the new source.";
  case SourceError::CANCELLED:
    return "Work was cancelled. Reconcile reports the authoritative accepted state.";
  case SourceError::WOULD_BLOCK:
    return "Shared storage is busy. Retry when retained work releases capacity.";
  case SourceError::IO_ERROR:
    return "The read-only fixture could not be read. Check editable-baseline.txt next to the executable.";
  case SourceError::UNSUPPORTED:
    return "This source does not support the requested operation.";
  default:
    return "Source failure (code " + std::to_string(static_cast<int>(error.code)) + ").";
  }
}

std::string describe(const EditableDocumentError &error) {
  if (error.source) {
    return describe(*error.source);
  }

  switch (error.code) {
  case TextDocumentError::EMPTY:
    return "No history transition is available for this action.";
  case TextDocumentError::STALE:
    return "The preparation is stale. Prepare again without retargeting the old edit.";
  case TextDocumentError::CONFLICT:
    return "The baseline changed. Recover baseline explicitly accepts the new source.";
  case TextDocumentError::NOT_BOUNDARY:
    return "A selected byte edge is not a complete grapheme boundary.";
  case TextDocumentError::INVALID_TEXT:
    return "Text validation failed at byte " + std::to_string(error.byteOffset) + ".";
  case TextDocumentError::WOULD_BLOCK:
    return "The history storage limit refused this operation.";
  default:
    return "Edit failure (code " + std::to_string(static_cast<int>(error.code)) + ").";
  }
}

std::string finish(EditableDocument &model, PreparedDocumentEdit &prepared, std::stop_token stop) {
  while (prepared.state() != EditableDocumentPreparationState::READY) {
    auto progress = model.advanceEdit(prepared, stop);

    if (!progress) {
      return describe(progress.error());
    }
  }

  return {};
}

bool isAsciiWhitespace(std::byte value) noexcept {
  switch (std::to_integer<unsigned char>(value)) {
  case ' ':
  case '\t':
  case '\n':
  case '\r':
  case '\f':
  case '\v':
    return true;
  default:
    return false;
  }
}

std::expected<EditableDocumentReceipt, std::string>
initializeModelSelection(EditableDocument &model, const EditableDocumentObservation &observation,
                         std::stop_token stop) {
  constexpr std::string_view INITIAL_WORD = "Replace";
  std::array<std::byte, INITIAL_WORD.size() + 1> prefix{};
  auto read = model.read({observation.version.revision, 0}, prefix, stop);

  if (!read) {
    return std::unexpected(describe(read.error()));
  }

  EditableDocumentSelection selection{};

  const bool matchingWord =
    read->bytesRead >= INITIAL_WORD.size() && std::memcmp(prefix.data(), INITIAL_WORD.data(), INITIAL_WORD.size()) == 0;
  const bool wordAtEnd = read->bytesRead == INITIAL_WORD.size() && read->finalEnd;
  const bool followedByWhitespace =
    read->bytesRead > INITIAL_WORD.size() && isAsciiWhitespace(prefix[INITIAL_WORD.size()]);

  // A non-ASCII continuation may extend the final grapheme. Conservatively
  // use the neutral entry selection unless the demo word has a known delimiter.
  if (matchingWord && (wordAtEnd || followedByWhitespace)) {
    selection = {INITIAL_WORD.size(), 0};
  }

  // Empty replacements can only select existing bytes. Changed or short
  // baselines use the neutral entry position; no literal text is ever inserted.
  auto prepared = model.beginEdit(observation.version, {}, selection, TextHistoryKind::PROGRAMMATIC, {}, stop);

  if (!prepared) {
    return std::unexpected(describe(prepared.error()));
  }

  auto failure = finish(model, *prepared, stop);

  if (!failure.empty()) {
    return std::unexpected(std::move(failure));
  }

  auto accepted = model.commitEdit(std::move(*prepared), stop);

  if (!accepted) {
    return std::unexpected(describe(accepted.error()));
  }

  return *accepted;
}

std::string initializeSelection(Session &session, const EditableDocumentObservation &observation,
                                std::stop_token stop) {
  if (session.initialized[session.source]) {
    return {};
  }

  auto initialized = initializeModelSelection(*session.model, observation, stop);

  if (!initialized) {
    return initialized.error();
  }

  session.accepted = *initialized;
  session.initialized[session.source] = true;

  return {};
}

void retainAcceptance(Session &session, const EditableDocumentReceipt &receipt, std::stop_token stop) {
  // This scalar assignment cannot allocate. Completion construction, provider
  // observation and cooperative cancellation may fail after logical acceptance.
  session.accepted = receipt;

  if (session.afterAccept) {
    session.afterAccept(stop);
  }
}

std::string publish(Session &session, PreparedDocumentEdit &prepared, std::stop_token stop) {
  auto accepted = session.model->commitEdit(std::move(prepared), stop);

  if (!accepted) {
    return describe(accepted.error());
  }

  retainAcceptance(session, *accepted, stop);

  return {};
}

void mapPlaces(Session &session, Reply &reply, std::stop_token stop) {
  if (!reply.observation || reply.observation->sourceFailure) {
    return;
  }

  auto &places = session.sourcePlaces[session.source];

  for (std::size_t index = 0; index < places.size(); ++index) {
    auto &place = places[index];

    if (!place || place->version.resource != reply.observation->version.resource) {
      continue;
    }

    reply.unresolvedPlaces[index] = true;

    auto bookmark =
      ModelBookmark::create(place->version.resource,
                            {.kind = PositionKind::TEXT, .offset = place->offset, .revision = place->version.revision});

    if (!bookmark) {
      continue;
    }

    // Each publication revision receives its own intent generation. A repeated
    // command at the same revision can still carry a new independent view mark.
    static_assert(sizeof(std::uint64_t) >= sizeof(std::size_t));
    if (session.positionSequence == std::numeric_limits<std::uint64_t>::max()) {
      continue;
    }

    const auto sequence = ++session.positionSequence;
    const PositionRequest request{place->delivery, reply.observation->version.revision, sequence, *bookmark};

    for (;;) {
      auto mapped = session.model->resolve(request, stop);

      if (!mapped || stop.stop_requested()) {
        break;
      }

      if (mapped->state == PositionResolution::PENDING) {
        continue;
      }

      if (positionReplyMatches(request, *mapped) &&
          (mapped->state == PositionResolution::EXACT || mapped->state == PositionResolution::NEAREST)) {
        reply.places[index] = mapped->position.offset;
        reply.unresolvedPlaces[index] = false;
        place->version = reply.observation->version;
        place->offset = mapped->position.offset;
      }

      break;
    }
  }
}

std::string transact(Session &session, const Command &command, std::shared_ptr<EditableDocument> candidate,
                     std::stop_token stop) {
  if (command.action == Action::OBSERVE) {
    auto observation = session.model->observe(stop);

    return observation ? initializeSelection(session, *observation, stop) : describe(observation.error());
  }

  if (command.generation != session.generation) {
    return "The action belongs to a retired source generation. Reconcile before editing.";
  }

  if (command.action == Action::PREPARE || command.action == Action::UNDO || command.action == Action::REDO) {
    session.prepared.reset();
  }

  if (!command.inputFailure.empty()) {
    return command.inputFailure;
  }

  auto observation = session.model->observe(stop);

  if (!observation) {
    return describe(observation.error());
  }

  if (command.action == Action::CANCEL) {
    session.prepared.reset();
    session.model->stopGrouping();

    return {};
  }

  if (command.action == Action::SWITCH_SOURCE) {
    if (command.source >= session.sources.size() || !session.sources[command.source]) {
      return "This source is not configured.";
    }

    session.prepared.reset();
    session.model->stopGrouping();
    session.model = session.sources[command.source];
    session.source = command.source;
    session.generation = session.generations[command.source];

    auto selected = session.model->observe(stop);

    return selected ? initializeSelection(session, *selected, stop) : describe(selected.error());
  }

  if (command.action == Action::RECOVER) {
    if (!candidate) {
      return "A cold recovery model was not supplied.";
    }

    auto candidateState = candidate->observe(stop);

    if (!candidateState || candidateState->sourceFailure) {
      return candidateState ? describe(*candidateState->sourceFailure) : describe(candidateState.error());
    }

    auto initialized = initializeModelSelection(*candidate, *candidateState, stop);

    if (!initialized) {
      return initialized.error();
    }

    if (stop.stop_requested()) {
      return describe(DocumentError{SourceError::CANCELLED, {}, {}});
    }

    // Qualification and selection proof finished on the candidate. Only now
    // retire the old overlay, preparation, history owner and reading marks.
    session.prepared.reset();
    session.model->stopGrouping();
    session.model = std::move(candidate);
    session.sources[session.source] = session.model;
    session.generation = command.targetGeneration;
    session.generations[session.source] = session.generation;
    session.initialized[session.source] = true;
    session.sourcePlaces[session.source] = {};
    session.accepted = *initialized;

    return {};
  }

  if (command.action == Action::CONFLICT) {
    if (session.source != 1 || !session.controlled) {
      return "Select Custom before requesting a controlled source conflict.";
    }

    session.controlled->replace("Replace external baseline.\nRecover explicitly to accept this source.\n");
    // replace() released the provider lock before the model requalifies it.
    auto conflicted = session.model->observe(stop);

    return conflicted && conflicted->sourceFailure ? describe(*conflicted->sourceFailure)
                                                   : "The controlled source changed; reconcile its status.";
  }

  if (!command.expected || command.expected != observation->version) {
    return "The displayed edit version is stale. Reconcile before editing.";
  }

  if (observation->sourceFailure) {
    return describe(*observation->sourceFailure);
  }

  if (command.action == Action::PREPARE) {
    if (!command.selection || *command.selection != observation->selection) {
      return "The displayed selection changed. The original edit target was not replaced; reconcile and retry.";
    }

    const auto first = std::min(command.selection->cursor, command.selection->anchor);
    const auto last = std::max(command.selection->cursor, command.selection->anchor);

    if (command.replacement.size() > std::numeric_limits<std::uint64_t>::max() - first) {
      return "The replacement selection cannot be represented.";
    }

    const std::array changes{EditableTextReplacement{first, last, command.replacement}};
    auto prepared = session.model->beginEdit(*command.expected, changes, {first + command.replacement.size(), first},
                                             TextHistoryKind::PROGRAMMATIC, {}, stop);

    if (!prepared) {
      return describe(prepared.error());
    }

    session.prepared = std::move(*prepared);

    auto failure = finish(*session.model, *session.prepared, stop);

    if (stop.stop_requested()) {
      session.prepared.reset();
    }

    return failure;
  }

  if (command.action == Action::COMMIT) {
    if (!session.prepared || session.prepared->state() != EditableDocumentPreparationState::READY) {
      return "Prepare a complete edit before committing.";
    }

    auto failure = publish(session, *session.prepared, stop);

    if (failure.empty()) {
      session.prepared.reset();
    }

    return failure;
  }

  auto traversal = command.action == Action::UNDO ? session.model->beginUndo(*command.expected, {}, stop)
                                                  : session.model->beginRedo(*command.expected, {}, stop);

  if (!traversal) {
    return describe(traversal.error());
  }

  session.prepared.reset();

  auto failure = finish(*session.model, *traversal, stop);

  return failure.empty() ? publish(session, *traversal, stop) : failure;
}
} // namespace

std::shared_ptr<const Reply> Worker::operator()(const Command &command, std::stop_token stop) const {
  std::stop_callback appCancellation(stop, [signal = cancellation] {
    if (signal) {
      signal->request_stop();
    }
  });

  if (cancellation) {
    stop = cancellation->get_token();
  }

  std::lock_guard lock(session->gate);

  if (!session->sources[session->source]) {
    session->sources[session->source] = session->model;
  }

  if (command.generation == session->generation) {
    auto &places = session->sourcePlaces[session->source];

    for (std::size_t index = 0; index < places.size(); ++index) {
      if (command.places[index]) {
        places[index] = command.places[index];
      }
    }
  }

  Reply reply;

  reply.failure = transact(*session, command, candidate, stop);
  reply.generation = session->generation;
  reply.source = session->source;
  reply.prepared = session->prepared && session->prepared->state() == EditableDocumentPreparationState::READY;

  auto observation = session->model->observe(stop);

  if (observation) {
    reply.observation = *observation;

    if (observation->sourceFailure && reply.failure.empty()) {
      reply.failure = describe(*observation->sourceFailure);
    }

    if (session->accepted && session->accepted->version.resource == observation->version.resource) {
      reply.accepted = session->accepted;
    }
  } else if (reply.failure.empty()) {
    reply.failure = describe(observation.error());
  }

  mapPlaces(*session, reply, stop);

  return std::make_shared<const Reply>(std::move(reply));
}
} // namespace editableGuide

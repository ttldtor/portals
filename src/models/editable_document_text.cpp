// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include "editable_document_text.hpp"

#include <utf8proc.h>

#include <algorithm>
#include <limits>

namespace portals::detail {
namespace {
constexpr auto MAX_OFFSET = std::numeric_limits<std::uint64_t>::max();
constexpr std::size_t MAPPING_ALLOCATION_ALLOWANCE = 1024;

std::size_t utf8ScalarLength(unsigned char lead) noexcept {
  if (lead <= 0x7f) {
    return 1;
  }

  if (lead >= 0xc2 && lead <= 0xdf) {
    return 2;
  }

  if (lead >= 0xe0 && lead <= 0xef) {
    return 3;
  }

  return lead >= 0xf0 && lead <= 0xf4 ? 4 : 0;
}

bool validAffinity(PositionAffinity affinity) noexcept {
  return affinity == PositionAffinity::FORWARD || affinity == PositionAffinity::BACKWARD;
}

bool validDomain(TextMappingDomain domain) noexcept {
  return domain.first <= domain.last && (!domain.exactExtent || domain.last <= *domain.exactExtent);
}

void mapOffset(ModelPosition &position, TextSplice change, bool &nearest) noexcept {
  if (position.offset < change.offset) {
    return;
  }

  const auto end = change.offset + change.erased;

  if (position.offset > end) {
    position.offset = position.offset - change.erased + change.inserted;

    return;
  }

  if (change.erased != 0 && position.offset == end) {
    position.offset = change.offset + change.inserted;

    return;
  }

  nearest = nearest || (position.offset > change.offset && position.offset < end);
  position.offset = change.offset + (position.affinity == PositionAffinity::FORWARD ? change.inserted : 0);
}

template <class T> void appendBounded(std::vector<T> &values, T value, std::size_t capacity) noexcept {
  if (values.size() == capacity) {
    values.erase(values.begin());
  }

  values.push_back(value);
}
} // namespace

bool TextMappingCore::valid(ModelResource resource, TextMappingDomain domain, TextAnchorOptions options,
                            std::uint64_t revision, std::uint64_t contentState) noexcept {
  return resource.identity.instance && resource.identity.epoch && resource.lineage && validDomain(domain) &&
         options.maxChanges && options.maxChanges != std::numeric_limits<std::size_t>::max() && revision &&
         contentState;
}

std::expected<std::size_t, SourceError> TextMappingCore::storageBytes(TextAnchorOptions options) noexcept {
  constexpr auto perChange = sizeof(ChangeNode) + sizeof(RevisionState) + sizeof(TextSplice);
  constexpr auto overhead = sizeof(TextMappingCore) + sizeof(RevisionState) + MAPPING_ALLOCATION_ALLOWANCE;

  if (!options.maxChanges || options.maxChanges > (std::numeric_limits<std::size_t>::max() - overhead) / perChange) {
    return std::unexpected(SourceError::INVALID_ARGUMENT);
  }

  return overhead + perChange * options.maxChanges;
}

TextMappingCore::TextMappingCore(ModelResource resource, TextMappingDomain domain, TextAnchorOptions options,
                                 std::uint64_t revision, std::uint64_t contentState)
    : resource_(resource), options_(options), nodes_(0), revisions_(0), forward_(0), largestState_(contentState) {
  // Count construction stays inside the caller's fallible allocation boundary on MSVC Debug.
  nodes_.reserve(options.maxChanges);
  revisions_.reserve(options.maxChanges + 1);
  forward_.reserve(options.maxChanges);
  revisions_.push_back({revision, contentState, domain});
}

const TextMappingCore::ChangeNode *TextMappingCore::node(std::uint64_t state) const noexcept {
  const auto found = std::ranges::find(nodes_, state, &ChangeNode::state);

  return found == nodes_.end() ? nullptr : &*found;
}

void TextMappingCore::publish(std::uint64_t state, TextMappingDomain domain) noexcept {
  appendBounded(revisions_, RevisionState{revision() + 1, state, domain}, options_.maxChanges + 1);
}

std::expected<void, SourceError> TextMappingCore::edit(TextSplice change, std::uint64_t contentState) noexcept {
  const auto current = domain();

  if (change.offset < current.first || change.offset > current.last || change.erased > current.last - change.offset ||
      change.inserted > MAX_OFFSET - (current.last - change.erased) ||
      (current.exactExtent && change.inserted > MAX_OFFSET - (*current.exactExtent - change.erased)) ||
      contentState <= largestState_) {
    return std::unexpected(SourceError::INVALID_ARGUMENT);
  }

  if (revision() == MAX_OFFSET) {
    return std::unexpected(SourceError::IDENTITY_EXHAUSTED);
  }

  auto next = current;

  next.last = current.last - change.erased + change.inserted;

  if (next.exactExtent) {
    next.exactExtent = *next.exactExtent - change.erased + change.inserted;
  }

  appendBounded(nodes_, ChangeNode{contentState, revisions_.back().state, change}, options_.maxChanges);
  largestState_ = contentState;
  publish(contentState, next);

  return {};
}

std::expected<void, SourceError> TextMappingCore::traverse(std::uint64_t contentState,
                                                           TextMappingDomain target) noexcept {
  if (!contentState || contentState > largestState_ || !validDomain(target)) {
    return std::unexpected(SourceError::INVALID_ARGUMENT);
  }

  if (revision() == MAX_OFFSET) {
    return std::unexpected(SourceError::IDENTITY_EXHAUSTED);
  }

  for (const auto &known : revisions_) {
    if (known.state == contentState && known.domain != target) {
      return std::unexpected(SourceError::INVALID_ARGUMENT);
    }
  }

  publish(contentState, target);

  return {};
}

std::expected<ModelBookmark, SourceError> TextMappingCore::bookmark(std::uint64_t offset,
                                                                    PositionAffinity affinity) const {
  const auto current = domain();

  if (offset < current.first || offset > current.last || !validAffinity(affinity)) {
    return std::unexpected(SourceError::INVALID_ARGUMENT);
  }

  return ModelBookmark::create(resource_, {PositionKind::TEXT, {}, offset, revision(), affinity});
}

std::expected<TextMappedPosition, SourceError> TextMappingCore::map(const ModelBookmark &bookmark,
                                                                    std::stop_token stop) const {
  if (stop.stop_requested()) {
    return std::unexpected(SourceError::CANCELLED);
  }

  TextMappedPosition reply;

  if (bookmark.resource() != resource_) {
    reply.state = PositionResolution::INCOMPATIBLE;

    return reply;
  }

  auto position = bookmark.position();

  if (position.kind != PositionKind::TEXT) {
    reply.state = PositionResolution::UNSUPPORTED;

    return reply;
  }

  const auto origin = std::ranges::find(revisions_, position.revision, &RevisionState::revision);

  if (origin == revisions_.end()) {
    return reply;
  }

  if (position.offset < origin->domain.first || position.offset > origin->domain.last ||
      !validAffinity(position.affinity)) {
    return std::unexpected(SourceError::INVALID_ARGUMENT);
  }

  auto from = origin->state;
  auto to = revisions_.back().state;
  bool nearest{};

  forward_.clear();

  // Tokens increase along edit edges, including branches. Walk only the bounded retained proof.
  while (from != to) {
    const auto *edge = node(std::max(from, to));

    if (!edge) {
      return reply;
    }

    if (from > to) {
      mapOffset(position, {edge->change.offset, edge->change.inserted, edge->change.erased}, nearest);
      from = edge->parent;
    } else {
      forward_.push_back(edge->change);
      to = edge->parent;
    }
  }

  for (auto change = forward_.rbegin(); change != forward_.rend(); ++change) {
    mapOffset(position, *change, nearest);
  }

  position.revision = revision();
  reply.state = nearest ? PositionResolution::NEAREST : PositionResolution::EXACT;
  reply.position = position;

  return reply;
}

std::uint64_t TextMappingCore::revision() const noexcept {
  return revisions_.back().revision;
}

TextMappingDomain TextMappingCore::domain() const noexcept {
  return revisions_.back().domain;
}

bool EditableTextCheckpoint::reusable(EditableDocumentVersion target, EditableTextProofOptions options,
                                      std::uint64_t first) const noexcept {
  return version == target && policy == EDITABLE_TEXT_POLICY && maxClusterBytes == options.maxClusterBytes &&
         cursor <= first;
}

EditableTextScanner::EditableTextScanner(EditableDocumentVersion target, std::uint64_t begin, std::uint64_t end,
                                         EditableTextProofOptions bounds,
                                         const EditableTextCheckpoint *trusted) noexcept
    : version(target), options(bounds), first(begin), last(end), searchEnd(begin) {
  if (trusted && trusted->reusable(target, bounds, begin)) {
    fallback = *trusted;
    searchFloor = trusted->cursor;
  }

  // A checkpoint is a lower bound for reverse search, not permission to bypass a
  // newer local reset. This keeps warm and cold proofs identical after an observed LF.
  if (begin == searchFloor) {
    resumeCheckpoint();
  }
}

void EditableTextScanner::resumeCheckpoint() noexcept {
  phase = Phase::SCAN;

  if (fallback) {
    cursor = fallback->cursor;
    clusterOrigin = fallback->clusterOrigin;
    previous = fallback->previous;
    state = fallback->state;
    hasPrevious = fallback->hasPrevious;
  } else {
    cursor = 0;
  }
}

void EditableTextScanner::fail(TextErrorKind kind, std::uint64_t offset) noexcept {
  error = EditableTextProofError{DocumentError{SourceError::INVALID_ARGUMENT, {}, {}}, kind, offset};
  phase = Phase::FAILED;
}

void EditableTextScanner::fail(SourceError code, std::uint64_t offset) noexcept {
  error = EditableTextProofError{DocumentError{code, {}, {}}, {}, offset};
  phase = Phase::FAILED;
}

bool EditableTextScanner::accountByte() noexcept {
  if (examined == MAX_OFFSET) {
    fail(SourceError::POSITION_EXHAUSTED, cursor);

    return false;
  }

  ++examined;

  return true;
}

std::pair<std::uint64_t, std::size_t> EditableTextScanner::reverseWindow(std::size_t capacity) noexcept {
  if (reverseNext == reverseEnd) {
    const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(capacity, searchEnd - searchFloor));

    reverseFirst = searchEnd - count;
    reverseNext = reverseFirst;
    reverseEnd = searchEnd;
    resetCandidate.reset();
  }

  return {reverseNext, static_cast<std::size_t>(std::min<std::uint64_t>(capacity, reverseEnd - reverseNext))};
}

std::size_t EditableTextScanner::seekReset(std::span<const std::byte> bytes, std::uint64_t offset) noexcept {
  std::size_t processed{};

  // A provider initializes a prefix, which may omit the most recent LF in this reverse
  // block. Keep only scalar interval/candidate metadata and read the remaining tail first.
  for (std::size_t i = bytes.size(); i > 0; --i) {
    if (!accountByte()) {
      return processed;
    }

    ++processed;

    if (bytes[i - 1] == std::byte{'\n'}) {
      resetCandidate = offset + i - 1;

      break;
    }
  }

  reverseNext = offset + bytes.size();

  if (reverseNext != reverseEnd) {
    return processed;
  }

  if (resetCandidate) {
    // LF is ASCII, never a continuation. GB4 forces the following break; GB3 is CR x LF,
    // never LF x next. The observed reset supersedes older RI/EP/Indic checkpoint state.
    cursor = *resetCandidate + 1;
    clusterOrigin = *resetCandidate;
    previous = '\n';
    state = 0;
    hasPrevious = true;
    phase = Phase::SCAN;

    return processed;
  }

  searchEnd = reverseFirst;

  if (searchEnd == searchFloor) {
    resumeCheckpoint();
  }

  return processed;
}

void EditableTextScanner::acceptScalar(std::int32_t cp) noexcept {
  const auto boundary = !hasPrevious || utf8proc_grapheme_break_stateful(previous, cp, &state);

  if (boundary) {
    if (navigation && nearest && scalarOrigin > last) {
      nearestRight = scalarOrigin;
      phase = Phase::READY;
    }

    clusterOrigin = scalarOrigin;
  }

  const auto edge = [&](std::uint64_t offset, bool &proven) {
    if (offset < scalarOrigin || offset >= cursor) {
      return;
    }

    if (offset == scalarOrigin && boundary) {
      proven = true;
    } else if (navigation) {
      nearest = true;
      nearestLeft = clusterOrigin;
    } else {
      fail(TextErrorKind::NOT_BOUNDARY, offset);
    }
  };

  edge(first, firstBoundary);

  if (phase != Phase::FAILED) {
    edge(last, lastBoundary);
  }

  previous = cp;
  hasPrevious = true;

  if (phase == Phase::FAILED) {
    return;
  }

  if (cursor - clusterOrigin > options.maxClusterBytes) {
    fail(TextErrorKind::CLUSTER_LIMIT, clusterOrigin);

    return;
  }

  if (firstBoundary && lastBoundary) {
    phase = Phase::READY;
  }
}

std::size_t EditableTextScanner::consume(std::span<const std::byte> bytes) noexcept {
  std::size_t processed{};

  for (const auto byte : bytes) {
    if (phase != Phase::SCAN || !accountByte()) {
      break;
    }

    const auto value = std::to_integer<unsigned char>(byte);

    if (!scalarSize) {
      scalarOrigin = cursor;
      scalarLength = utf8ScalarLength(value);
    }

    ++processed;

    if (cursor == MAX_OFFSET) {
      fail(SourceError::POSITION_EXHAUSTED, cursor);

      break;
    }

    ++cursor;

    if (!scalarLength || (scalarSize && (value < 0x80 || value > 0xbf))) {
      fail(TextErrorKind::INVALID_UTF8, scalarOrigin);

      break;
    }

    scalar[scalarSize++] = byte;

    if (scalarSize == scalarLength) {
      utf8proc_int32_t cp{};
      const auto length = utf8proc_iterate(reinterpret_cast<const utf8proc_uint8_t *>(scalar.data()),
                                           static_cast<utf8proc_ssize_t>(scalarSize), &cp);

      if (length < 0) {
        fail(TextErrorKind::INVALID_UTF8, scalarOrigin);

        break;
      }

      scalarSize = 0;
      acceptScalar(cp);
    }
  }

  return processed;
}

void EditableTextScanner::finishEnd() noexcept {
  if (phase != Phase::SCAN) {
    return;
  }

  if (scalarSize) {
    fail(TextErrorKind::INVALID_UTF8, scalarOrigin);

    return;
  }

  if (last > cursor) {
    fail(SourceError::INVALID_ARGUMENT, last);

    return;
  }

  firstBoundary = firstBoundary || first == cursor;
  lastBoundary = lastBoundary || last == cursor;

  if (navigation && nearest) {
    nearestRight = cursor;
    phase = Phase::READY;
  } else if (firstBoundary && lastBoundary) {
    phase = Phase::READY;
  } else {
    fail(TextErrorKind::NOT_BOUNDARY, firstBoundary ? last : first);
  }
}

EditableTextCheckpoint EditableTextScanner::checkpoint() const noexcept {
  return {version, policy, options.maxClusterBytes, cursor, clusterOrigin, previous, state, hasPrevious};
}
} // namespace portals::detail

namespace portals {
EditableTextProof::State::State(SourceCredit bytes, SourceCredit active, EditableDocumentVersion version,
                                std::uint64_t first, std::uint64_t last, EditableTextProofOptions options,
                                std::size_t size, const detail::EditableTextCheckpoint *checkpoint)
    : credit(std::move(bytes)), work(std::move(active)), scanner(version, first, last, options, checkpoint),
      window(new std::byte[size]), capacity(size) {
}

EditableTextProof::EditableTextProof() noexcept = default;
EditableTextProof::~EditableTextProof() = default;
EditableTextProof::EditableTextProof(EditableTextProof &&) noexcept = default;
EditableTextProof &EditableTextProof::operator=(EditableTextProof &&) noexcept = default;

EditableTextProof::EditableTextProof(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {
}
} // namespace portals
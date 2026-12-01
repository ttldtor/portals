// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include "mixed_document_projection.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <new>
#include <string>
#include <thread>
#include <utf8proc.h>

namespace portals::detail {
namespace {
struct ProjectionFailure {
  SourceError error;
};

struct QuantumComplete {};

[[noreturn]] void fail(SourceError error) {
  throw ProjectionFailure{error};
}

constexpr std::size_t METADATA_ALLOWANCE = 64 * 1024;

std::size_t addSize(std::size_t first, std::size_t second) {
  if (second > std::numeric_limits<std::size_t>::max() - first) {
    fail(SourceError::PAGE_TOO_LARGE);
  }

  return first + second;
}

std::size_t multiplySize(std::size_t first, std::size_t second) {
  if (second && first > std::numeric_limits<std::size_t>::max() / second) {
    fail(SourceError::PAGE_TOO_LARGE);
  }

  return first * second;
}

std::size_t continuityWork(std::size_t fragments) {
  if (fragments < 2) {
    return 0;
  }

  auto first = fragments;
  auto second = fragments - 1;

  if (first % 2 == 0) {
    first /= 2;
  } else {
    second /= 2;
  }

  return multiplySize(first, second);
}

bool continuityFits(std::size_t fragments, std::size_t limit) noexcept {
  if (fragments < 2) {
    return true;
  }

  auto first = fragments;
  auto second = fragments - 1;

  if (first % 2 == 0) {
    first /= 2;
  } else {
    second /= 2;
  }

  return first <= limit / second;
}

std::uint64_t addPosition(std::uint64_t first, std::uint64_t second) {
  if (second > std::numeric_limits<std::uint64_t>::max() - first) {
    fail(SourceError::POSITION_EXHAUSTED);
  }

  return first + second;
}

struct Attributes {
  CellStyle style;
  std::optional<MixedAnchor> link;
  bool operator==(const Attributes &) const = default;
};

std::size_t rowBytes(const MixedProjectionRow &row) {
  if (const auto *text = std::get_if<MixedProjectionTextRow>(&row)) {
    return text->text.bytes().size();
  }

  return 0;
}

MixedAnchor rowAnchor(const MixedProjectionRow &row, ModelResource resource, std::uint64_t revision) {
  return std::visit(
    [&](const auto &value) -> MixedAnchor {
      using Row = std::remove_cvref_t<decltype(value)>;

      if constexpr (std::same_as<Row, MixedProjectionTextRow>) {
        return {resource, revision, MixedTextPosition{value.block, value.begin}};
      } else {
        const auto fraction = static_cast<std::uint32_t>(
          (value.rowWithinImage * MixedImagePosition::IMAGE_END + value.totalRows - 1) / value.totalRows);

        return {resource, revision, MixedImagePosition{value.block, fraction}};
      }
    },
    row);
}
} // namespace

MixedReadLimits mixedProjectionReadLimits(const MixedProjectionConfig &config) noexcept {
  constexpr std::size_t SOURCE_WORK_DIVISOR = 16;
  const auto share = config.workBytes / SOURCE_WORK_DIVISOR;
  auto first = std::size_t{1};
  auto last = std::max<std::size_t>(1, share / sizeof(MixedFragment));

  while (first < last) {
    const auto middle = first + (last - first + 1) / 2;

    if (continuityFits(middle, share)) {
      first = middle;
    } else {
      last = middle - 1;
    }
  }

  return {std::max<std::size_t>(1, share), first, std::max<std::size_t>(1, share / sizeof(MixedTextSpan))};
}

struct MixedProjectionWork::State {
  SourceCredit credit;
  std::shared_ptr<MixedDocumentSource> source;
  MixedProjectionConfig config;
  std::shared_ptr<MixedProjectionFrame> frame;
  MixedReadRequest read;
  std::thread::id creator;
  std::optional<SourceError> error;
  bool ready{};
  bool locating{};
  bool replay{};
  bool clamped{};
  bool global{};
  std::optional<MixedAnchor> seek;
  std::uint64_t targetRow{};
  std::uint64_t row{};
  std::size_t remaining{};
  std::size_t payload{};
  MixedReadLimits readLimits;
  std::size_t readWork{};

  MixedDocumentSlice page;
  std::size_t fragment{};
  std::size_t byte{};
  std::size_t span{};
  bool fragmentStarted{};
  bool pageRead{};
  SourceCursor cycleCheckpoint;
  std::uint64_t cyclePower{1};
  std::uint64_t cycleDistance{};
  bool haveCycleCheckpoint{};

  std::optional<RowId> block;
  std::uint64_t nextByte{};
  bool blockHadRows{};
  bool pendingCR{};
  bool crValidated{};
  std::uint64_t crOffset{};
  Attributes crAttributes;
  std::array<char, 4> scalarBytes{};
  std::size_t scalarSize{};
  std::size_t scalarExpected{};
  std::uint64_t scalarOffset{};
  Attributes scalarAttributes;
  bool scalarBoundary{};
  bool decoded{};
  char32_t scalar{};
  bool boundaryKnown{};
  bool scalarBreak{};
  std::int32_t followingGraphemeState{};

  std::string cluster;
  std::uint64_t clusterBegin{};
  std::uint64_t clusterEnd{};
  std::size_t clusterScalars{};
  Attributes clusterAttributes;
  std::optional<GraphemeText> measured;
  bool havePrevious{};
  std::int32_t previous{};
  std::int32_t graphemeState{};

  std::string line;
  std::vector<MixedProjectionRun> runs;
  std::int32_t column{};
  std::size_t graphemes{};
  std::uint64_t lineBegin{};
  std::uint64_t lineEnd{};
  bool touched{};

  std::optional<MixedProjectionImageRow> image;

  void spend(std::size_t amount) {
    if (amount > config.workBytes) {
      fail(SourceError::PAGE_TOO_LARGE);
    }

    if (amount > remaining) {
      throw QuantumComplete{};
    }

    remaining -= amount;
  }

  bool recording() const noexcept {
    return !locating && (frame->intent.tail || row >= targetRow);
  }

  void locate(std::uint64_t at) {
    const auto delta = frame->intent.rowDelta;

    if (delta >= 0) {
      targetRow = addPosition(at, static_cast<std::uint64_t>(delta));
    } else {
      const auto before = static_cast<std::uint64_t>(-(delta + 1)) + 1;

      if (!global && before > at) {
        fail(SourceError::UNSUPPORTED);
      }

      targetRow = before > at ? 0 : at - before;
    }

    locating = false;
    replay = true;
  }

  void resetScan() {
    spend(addSize(frame->rows.size(), 1));
    page = {};
    read = frame->intent.request;
    read.limits = readLimits;
    fragment = byte = span = 0;
    fragmentStarted = pageRead = false;
    haveCycleCheckpoint = false;
    cyclePower = 1;
    cycleDistance = 0;
    row = 0;
    block.reset();
    nextByte = 0;
    blockHadRows = pendingCR = crValidated = false;
    scalarSize = scalarExpected = 0;
    decoded = boundaryKnown = false;
    cluster.clear();
    clusterScalars = 0;
    measured.reset();
    havePrevious = false;
    previous = graphemeState = 0;
    line.clear();
    runs.clear();
    column = 0;
    graphemes = 0;
    touched = false;
    image.reset();
    frame->rows.clear();
    payload = 0;
    replay = false;
  }

  void finish(bool final) {
    frame->finalEnd = final;

    if (!frame->rows.empty()) {
      frame->firstAnchor =
        rowAnchor(frame->rows.front(), frame->intent.request.resource, frame->intent.request.revision.dataRevision);
    }

    if (global) {
      frame->globalTopRow = frame->intent.tail ? row - frame->rows.size() : targetRow;
    }

    ready = true;
    page = {};
  }

  void append(MixedProjectionRow value) {
    const auto height = static_cast<std::size_t>(frame->intent.viewport.height);

    if (frame->intent.tail && frame->rows.size() == height) {
      payload -= rowBytes(frame->rows.front());
      frame->rows.erase(frame->rows.begin());
    }

    const auto bytes = rowBytes(value);

    if (bytes > config.maxFrameBytes - payload) {
      fail(SourceError::PAGE_TOO_LARGE);
    }

    payload += bytes;
    frame->rows.push_back(std::move(value));
  }

  void advanceRow() {
    row = addPosition(row, 1);

    if (!frame->intent.tail && !locating &&
        frame->rows.size() == static_cast<std::size_t>(frame->intent.viewport.height)) {
      finish(false);
    }
  }

  void emitLine(std::uint64_t end) {
    const bool keep = recording();
    auto cost = std::size_t{1};

    if (keep) {
      cost = addSize(cost, addSize(multiplySize(line.size(), 2), runs.size()));

      if (frame->intent.tail) {
        cost = addSize(cost, frame->rows.size());
      }
    }

    spend(cost);

    if (keep) {
      auto text = GraphemeText::from(line, frame->intent.width,
                                     {config.maxFrameBytes, config.maxClusterBytes,
                                      static_cast<std::size_t>(frame->intent.viewport.width),
                                      static_cast<std::size_t>(frame->intent.viewport.width)});

      if (!text) {
        fail(SourceError::INVALID_REPLY);
      }

      // Copy into separately precharged immutable storage. Scanner capacities are reused.
      append(MixedProjectionTextRow{*block, lineBegin, end, std::move(*text), runs});
    }

    line.clear();
    runs.clear();
    column = 0;
    graphemes = 0;
    touched = false;
    lineBegin = lineEnd = end;
    blockHadRows = true;
    advanceRow();
  }

  void flushCluster() {
    if (cluster.empty()) {
      return;
    }

    if (!measured) {
      spend(addSize(multiplySize(cluster.size(), 2), clusterScalars));

      auto text =
        GraphemeText::from(cluster, frame->intent.width,
                           {multiplySize(config.maxClusterBytes, 6), multiplySize(config.maxClusterBytes, 6),
                            multiplySize(config.maxClusterBytes, 6), multiplySize(config.maxClusterBytes, 12)});

      if (!text) {
        fail(SourceError::INVALID_REPLY);
      }

      if ((text->graphemes().size() == 1 && text->graphemes().front().display == TextDisplay::UNSUPPORTED) ||
          text->measure() > frame->intent.viewport.width) {
        text = GraphemeText::from("?", frame->intent.width);
      }

      measured = std::move(*text);
    }

    const auto cells = measured->measure();

    if (column && cells > frame->intent.viewport.width - column) {
      emitLine(clusterBegin);

      if (ready) {
        return;
      }
    }

    if (locating) {
      if (const auto *mark = std::get_if<MixedTextPosition>(&seek->position);
          mark && mark->block == *block && mark->byteOffset >= clusterBegin && mark->byteOffset < clusterEnd) {
        if (mark->byteOffset != clusterBegin) {
          fail(SourceError::INVALID_CURSOR);
        }

        locate(row);
        return;
      }
    }

    spend(addSize(measured->bytes().size(), 1));

    if (!touched) {
      lineBegin = clusterBegin;
    }

    if (recording()) {
      if (measured->bytes().size() > config.maxFrameBytes - line.size()) {
        fail(SourceError::PAGE_TOO_LARGE);
      }

      line.append(measured->bytes());

      const auto count = measured->graphemes().size();

      if (!runs.empty() && runs.back().style == clusterAttributes.style && runs.back().link == clusterAttributes.link) {
        runs.back().count += count;
      } else {
        runs.push_back({column, graphemes, count, clusterAttributes.style, clusterAttributes.link});
      }

      graphemes += count;
    }

    column += cells;
    lineEnd = clusterEnd;
    touched = true;
    cluster.clear();
    clusterScalars = 0;
    measured.reset();
  }

  void consumeScalar() {
    if (pendingCR) {
      const bool pair = scalar == U'\n';

      if (!crValidated) {
        spend(1);

        if (pair) {
          if (scalarBoundary || scalarAttributes != crAttributes) {
            fail(SourceError::INVALID_REPLY);
          }

          if (locating) {
            if (const auto *mark = std::get_if<MixedTextPosition>(&seek->position);
                mark && mark->block == *block && mark->byteOffset == scalarOffset) {
              fail(SourceError::INVALID_CURSOR);
            }
          }
        }

        // Keep this phase across a yield: a full-quantum line must not repay validation forever.
        crValidated = true;
      }

      const auto end = pair ? scalarOffset + scalarSize : crOffset + 1;

      // Defer CR publication until the following scalar proves whether CRLF is one grapheme.
      emitLine(end);
      pendingCR = false;
      crValidated = false;

      if (pair) {
        decoded = boundaryKnown = false;
        scalarSize = scalarExpected = 0;
      }

      return;
    }

    if (scalar == U'\r' || scalar == U'\n') {
      flushCluster();

      if (ready || replay || !cluster.empty()) {
        return;
      }

      if (locating) {
        if (const auto *mark = std::get_if<MixedTextPosition>(&seek->position);
            mark && mark->block == *block && mark->byteOffset >= scalarOffset &&
            mark->byteOffset < scalarOffset + scalarSize) {
          if (mark->byteOffset != scalarOffset) {
            fail(SourceError::INVALID_CURSOR);
          }

          locate(row);
          return;
        }
      }

      if (scalar == U'\r') {
        spend(1);
        pendingCR = true;
        crValidated = false;
        crOffset = scalarOffset;
        crAttributes = scalarAttributes;
      } else {
        emitLine(scalarOffset + scalarSize);
      }

      havePrevious = false;
      graphemeState = 0;
      decoded = boundaryKnown = false;
      scalarSize = scalarExpected = 0;

      return;
    }

    if (!boundaryKnown) {
      spend(1);
      followingGraphemeState = graphemeState;
      scalarBreak = havePrevious && utf8proc_grapheme_break_stateful(previous, static_cast<std::int32_t>(scalar),
                                                                     &followingGraphemeState);
      boundaryKnown = true;

      if (!scalarBreak && !cluster.empty() && (scalarBoundary || scalarAttributes != clusterAttributes)) {
        fail(SourceError::INVALID_REPLY);
      }
    }

    if (scalarBreak && !cluster.empty()) {
      flushCluster();

      if (ready || replay || !cluster.empty()) {
        return;
      }
    }

    std::array<char, 6> escaped{};
    std::string_view bytes(scalarBytes.data(), scalarSize);

    if (scalar < 0x20 || (scalar >= 0x7f && scalar <= 0x9f)) {
      constexpr std::string_view DIGITS = "0123456789ABCDEF";

      escaped = {'\\',
                 'u',
                 '0',
                 '0',
                 DIGITS[(static_cast<unsigned>(scalar) >> 4) & 15],
                 DIGITS[static_cast<unsigned>(scalar) & 15]};
      bytes = std::string_view(escaped.data(), escaped.size());
    }

    if (bytes.size() > multiplySize(config.maxClusterBytes, 6) - cluster.size() ||
        scalarSize > config.maxClusterBytes || clusterScalars >= config.maxClusterBytes) {
      fail(SourceError::ROW_TOO_LARGE);
    }

    // The logical cluster limit counts original bytes, not escaped terminal-safe expansion.
    if (scalarOffset + scalarSize - (cluster.empty() ? scalarOffset : clusterBegin) > config.maxClusterBytes) {
      fail(SourceError::ROW_TOO_LARGE);
    }

    spend(addSize(bytes.size(), 1));

    if (cluster.empty()) {
      clusterBegin = scalarOffset;
      clusterAttributes = scalarAttributes;
    }

    cluster.append(bytes);
    clusterEnd = scalarOffset + scalarSize;
    ++clusterScalars;
    havePrevious = true;
    previous = static_cast<std::int32_t>(scalar);
    graphemeState = followingGraphemeState;
    decoded = boundaryKnown = false;
    scalarSize = scalarExpected = 0;
  }

  Attributes attributes(const MixedTextFragment &text, bool &boundary) {
    while (span < text.spans.size() && text.spans[span].end <= byte) {
      spend(1);
      ++span;
    }

    boundary = false;

    if (span && text.spans[span - 1].end == byte && byte != 0) {
      boundary = true;
    }

    if (span < text.spans.size() && text.spans[span].begin <= byte) {
      const auto &value = text.spans[span];

      boundary = boundary || (value.begin == byte && byte != 0);

      return {value.style, value.link};
    }

    return {text.style, {}};
  }

  void readByte(const MixedTextFragment &text) {
    bool endpoint{};
    const auto selected = attributes(text, endpoint);

    spend(1);

    const auto raw = static_cast<unsigned char>(text.bytes[byte]);

    if (!scalarSize) {
      scalarExpected = raw < 0x80                   ? 1
                       : raw >= 0xc2 && raw <= 0xdf ? 2
                       : raw >= 0xe0 && raw <= 0xef ? 3
                       : raw >= 0xf0 && raw <= 0xf4 ? 4
                                                    : 0;

      if (!scalarExpected) {
        fail(SourceError::INVALID_REPLY);
      }

      scalarOffset = text.offset + byte;
      scalarAttributes = selected;
      scalarBoundary = endpoint;
    } else if (raw < 0x80 || raw > 0xbf || selected != scalarAttributes || endpoint) {
      fail(SourceError::INVALID_REPLY);
    }

    scalarBytes[scalarSize++] = static_cast<char>(raw);
    ++byte;
    ++nextByte;

    if (scalarSize == scalarExpected) {
      utf8proc_int32_t value{};
      const auto count = utf8proc_iterate(reinterpret_cast<const utf8proc_uint8_t *>(scalarBytes.data()),
                                          static_cast<utf8proc_ssize_t>(scalarSize), &value);

      if (count != static_cast<utf8proc_ssize_t>(scalarSize)) {
        fail(SourceError::INVALID_REPLY);
      }

      scalar = static_cast<char32_t>(value);
      decoded = true;
      boundaryKnown = false;
    }
  }

  void finishBlock() {
    if (scalarSize) {
      fail(SourceError::INVALID_REPLY);
    }

    if (pendingCR) {
      emitLine(crOffset + 1);
      pendingCR = false;
      crValidated = false;

      if (ready) {
        return;
      }
    }

    flushCluster();

    if (ready || replay) {
      return;
    }

    if (locating) {
      if (const auto *mark = std::get_if<MixedTextPosition>(&seek->position);
          mark && mark->block == *block && mark->byteOffset == nextByte) {
        locate(!touched && blockHadRows && row ? row - 1 : row);
        return;
      }
    }

    if (touched || !blockHadRows) {
      emitLine(nextByte);

      if (ready) {
        return;
      }
    }

    block.reset();
    nextByte = 0;
    blockHadRows = pendingCR = crValidated = false;
    havePrevious = false;
    graphemeState = 0;
  }

  void startImage(const MixedImageFragment &value) {
    if (block) {
      fail(SourceError::INVALID_REPLY);
    }

    const auto metrics = frame->intent.geometry.units_per_cell;
    const auto extent = value.image.extent();

    if (metrics.width <= 0 || metrics.height <= 0 || !frame->intent.geometry.revision ||
        value.image.id().domain != frame->intent.geometry.resource_domain || extent.width <= 0 || extent.height <= 0 ||
        (frame->intent.geometry.provenance != RasterGeometryProvenance::NEGOTIATED &&
         frame->intent.geometry.provenance != RasterGeometryProvenance::EXPLICIT_OVERRIDE)) {
      fail(SourceError::UNSUPPORTED);
    }

    const auto width =
      static_cast<std::uint64_t>(frame->intent.viewport.width) * static_cast<std::uint64_t>(metrics.width);

    if (width > static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max())) {
      fail(SourceError::PAGE_TOO_LARGE);
    }

    const auto height =
      (width * static_cast<std::uint64_t>(extent.height) + static_cast<std::uint64_t>(extent.width) - 1) /
      static_cast<std::uint64_t>(extent.width);

    if (!height || height > static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max())) {
      fail(SourceError::PAGE_TOO_LARGE);
    }

    const auto rows =
      (height + static_cast<std::uint64_t>(metrics.height) - 1) / static_cast<std::uint64_t>(metrics.height);

    image = MixedProjectionImageRow{
      value.block, value.image, {static_cast<std::int32_t>(width), static_cast<std::int32_t>(height)}, 0, rows};
  }

  void imageRow() {
    if (locating) {
      if (const auto *mark = std::get_if<MixedImagePosition>(&seek->position); mark && mark->block == image->block) {
        spend(1);

        const auto within =
          std::min(image->totalRows - 1, image->totalRows * mark->fraction / MixedImagePosition::IMAGE_END);

        locate(addPosition(row, within));
        return;
      }
    }

    const bool keep = recording();
    auto cost = std::size_t{1};

    if (keep && frame->intent.tail) {
      cost = addSize(cost, frame->rows.size());
    }

    spend(cost);

    if (keep) {
      append(*image);
    }

    ++image->rowWithinImage;
    advanceRow();

    if (image->rowWithinImage == image->totalRows) {
      image.reset();
      ++fragment;
      fragmentStarted = false;
    }
  }

  void observeCursor(SourceCursor cursor) {
    if (!haveCycleCheckpoint) {
      cycleCheckpoint = cursor;
      haveCycleCheckpoint = true;
      cyclePower = 1;
      cycleDistance = 0;

      return;
    }

    if (cursor == cycleCheckpoint) {
      fail(SourceError::CURSOR_CYCLE);
    }

    ++cycleDistance;

    if (cycleDistance == cyclePower) {
      cycleCheckpoint = cursor;
      cycleDistance = 0;

      if (cyclePower > std::numeric_limits<std::uint64_t>::max() / 2) {
        fail(SourceError::POSITION_EXHAUSTED);
      }

      cyclePower *= 2;
    }
  }

  void endPage() {
    const auto next = page.continuation();

    if (next.edge == SourceEdge::MORE) {
      spend(1);
      observeCursor(next.next);
      read.start = {};
      read.start.kind = SourceAnchorKind::CURSOR;
      read.start.cursor = next.next;
      read.reveal.reset();
      page = {};
      fragment = byte = span = 0;
      fragmentStarted = false;

      return;
    }

    if (block || scalarSize || !cluster.empty()) {
      if (next.edge == SourceEdge::TEMPORARY_TAIL) {
        fail(SourceError::WOULD_BLOCK);
      }

      fail(SourceError::INVALID_REPLY);
    }

    if (locating) {
      fail(next.edge == SourceEdge::TEMPORARY_TAIL ? SourceError::WOULD_BLOCK : SourceError::ROW_NOT_FOUND);
    }

    const auto height = static_cast<std::uint64_t>(frame->intent.viewport.height);

    // A finite end clamps an overlarge row intent to the last complete viewport.
    if (!clamped && !frame->intent.tail && next.edge == SourceEdge::FINAL_END && row && frame->rows.size() < height &&
        targetRow > (row > height ? row - height : 0)) {
      targetRow = row > height ? row - height : 0;
      clamped = true;
      replay = true;

      return;
    }

    finish(next.edge == SourceEdge::FINAL_END);
  }

  void load(std::stop_token stop) {
    spend(readWork);

    auto loaded = source->load(read, stop);

    if (!loaded) {
      fail(loaded.error());
    }

    page = std::move(*loaded);
    fragment = byte = span = 0;
    fragmentStarted = false;

    if (!pageRead) {
      pageRead = true;

      if (const auto resolved = page.revealedAnchor()) {
        seek = resolved;
      }
    }
  }

  void step(std::stop_token stop) {
    if (replay) {
      resetScan();
    }

    if (decoded) {
      consumeScalar();

      return;
    }

    if (image) {
      imageRow();

      return;
    }

    if (!page.valid()) {
      load(stop);

      return;
    }

    const auto values = page.fragments();

    if (fragment == values.size()) {
      endPage();

      return;
    }

    if (const auto *value = std::get_if<MixedImageFragment>(&values[fragment])) {
      spend(1);
      startImage(*value);
      fragmentStarted = true;

      return;
    }

    const auto &text = std::get<MixedTextFragment>(values[fragment]);

    if (!fragmentStarted) {
      spend(1);

      if (!block) {
        if (text.offset != 0) {
          fail(SourceError::INVALID_CURSOR);
        }

        block = text.block;
        nextByte = lineBegin = lineEnd = 0;
        blockHadRows = false;
      } else if (*block != text.block || text.offset != nextByte) {
        fail(SourceError::INVALID_REPLY);
      }

      fragmentStarted = true;
      byte = span = 0;
    }

    if (byte != text.bytes.size()) {
      readByte(text);

      return;
    }

    if (text.blockEnd) {
      finishBlock();

      if (ready || replay || block) {
        return;
      }
    }

    ++fragment;
    fragmentStarted = false;
  }
};

MixedProjectionWork::MixedProjectionWork(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {
}

MixedProjectionWork::~MixedProjectionWork() = default;

std::expected<std::shared_ptr<MixedProjectionWork>, SourceError>
MixedProjectionWork::create(std::shared_ptr<MixedDocumentSource> source, MixedProjectionIntent intent,
                            MixedProjectionConfig config) {
  try {
    if (!source || intent.viewport.width <= 0 || intent.viewport.height <= 0 || !config.maxFrameCells ||
        !config.maxFrameBytes || !config.maxClusterBytes || !config.workBytes ||
        intent.request.resource != source->resource() || !intent.request.revision.dataRevision ||
        !intent.request.generation || (intent.anchor && intent.absoluteTopRow) ||
        (intent.request.reveal && intent.absoluteTopRow) ||
        (intent.rowDelta && !intent.anchor && !intent.request.reveal) ||
        (intent.tail && (intent.anchor || intent.request.reveal || intent.absoluteTopRow || intent.rowDelta)) ||
        (intent.width.ambiguous != AmbiguousWidth::NARROW && intent.width.ambiguous != AmbiguousWidth::WIDE) ||
        (intent.width.emoji != EmojiWidth::ONE && intent.width.emoji != EmojiWidth::TWO)) {
      return std::unexpected(SourceError::INVALID_ARGUMENT);
    }

    const auto cells =
      multiplySize(static_cast<std::size_t>(intent.viewport.width), static_cast<std::size_t>(intent.viewport.height));

    if (cells > config.maxFrameCells) {
      return std::unexpected(SourceError::PAGE_TOO_LARGE);
    }

    // The scanner remains live while one source load owns its independent work credit.
    if (source->budget()->options().maxWork < 2) {
      return std::unexpected(SourceError::PAGE_TOO_LARGE);
    }

    if (intent.anchor && !intent.request.reveal &&
        (intent.anchor->resource != source->resource() ||
         intent.anchor->revision != intent.request.revision.dataRevision)) {
      return std::unexpected(SourceError::REVISION_CHANGED);
    }

    if (!source->hasGlobalOrigin() &&
        (intent.absoluteTopRow || intent.tail || (intent.anchor && !intent.request.reveal))) {
      return std::unexpected(SourceError::UNSUPPORTED);
    }

    if (intent.request.start.kind != SourceAnchorKind::ENTRY && !intent.request.reveal) {
      return std::unexpected(SourceError::UNSUPPORTED);
    }

    const auto height = static_cast<std::size_t>(intent.viewport.height);
    const auto frameBytes =
      addSize(METADATA_ALLOWANCE,
              addSize(multiplySize(config.maxFrameBytes, 2),
                      addSize(multiplySize(cells, sizeof(Grapheme) * 2 + sizeof(MixedProjectionRun) * 2 + 16),
                              multiplySize(height, sizeof(MixedProjectionRow) * 2))));
    const auto workBytes = addSize(
      METADATA_ALLOWANCE,
      addSize(multiplySize(config.maxClusterBytes, 32),
              addSize(multiplySize(config.maxFrameBytes, 2),
                      multiplySize(static_cast<std::size_t>(intent.viewport.width), sizeof(MixedProjectionRun) * 2))));
    auto credit = source->budget()->reserve({addSize(frameBytes, workBytes), 0, 1, 0});

    if (!credit) {
      return std::unexpected(credit.error());
    }

    auto frameCredit = credit->split({frameBytes, 0, 0, 0});

    if (!frameCredit) {
      return std::unexpected(frameCredit.error());
    }

    auto frame = std::make_shared<MixedProjectionFrame>();

    frame->credit = std::move(*frameCredit);
    frame->intent = intent;
    frame->rows.reserve(height);

    auto state = std::make_unique<State>();

    state->credit = std::move(*credit);
    state->source = std::move(source);
    state->config = config;
    state->frame = std::move(frame);
    state->read = intent.request;
    state->readLimits = mixedProjectionReadLimits(config);

    const auto restrict = [](std::size_t requested, std::size_t limit) {
      return requested ? std::min(requested, limit) : limit;
    };

    state->readLimits.maxTextBytes = restrict(intent.request.limits.maxTextBytes, state->readLimits.maxTextBytes);
    state->readLimits.maxFragments = restrict(intent.request.limits.maxFragments, state->readLimits.maxFragments);
    state->readLimits.maxSpans = restrict(intent.request.limits.maxSpans, state->readLimits.maxSpans);
    state->read.limits = state->readLimits;
    state->readWork =
      addSize(1, addSize(state->readLimits.maxTextBytes,
                         addSize(continuityWork(state->readLimits.maxFragments),
                                 addSize(multiplySize(state->readLimits.maxFragments, sizeof(MixedFragment)),
                                         multiplySize(state->readLimits.maxSpans, sizeof(MixedTextSpan))))));

    if (state->readWork > config.workBytes) {
      return std::unexpected(SourceError::PAGE_TOO_LARGE);
    }

    state->creator = std::this_thread::get_id();
    state->seek = intent.request.reveal ? intent.request.reveal : intent.anchor;
    state->locating = state->seek.has_value();
    state->global = state->source->hasGlobalOrigin() && !intent.request.reveal;
    state->targetRow = intent.absoluteTopRow.value_or(0);
    state->cluster.reserve(multiplySize(config.maxClusterBytes, 6));
    state->line.reserve(config.maxFrameBytes);
    state->runs.reserve(static_cast<std::size_t>(intent.viewport.width));

    return std::shared_ptr<MixedProjectionWork>(new MixedProjectionWork(std::move(state)));
  } catch (const ProjectionFailure &failure) {
    return std::unexpected(failure.error);
  } catch (const std::bad_alloc &) {
    return std::unexpected(SourceError::NO_MEMORY);
  } catch (...) {
    return std::unexpected(SourceError::CALLBACK_FAILED);
  }
}

std::expected<MixedProjectionStep, SourceError> MixedProjectionWork::advance(std::stop_token stop) {
  if (std::this_thread::get_id() == state_->creator) {
    return std::unexpected(SourceError::WRONG_THREAD);
  }

  if (state_->error) {
    return std::unexpected(*state_->error);
  }

  if (stop.stop_requested()) {
    state_->error = SourceError::CANCELLED;
    return std::unexpected(SourceError::CANCELLED);
  }

  if (state_->ready) {
    return MixedProjectionStep{MixedProjectionState::READY, state_->frame};
  }

  state_->remaining = state_->config.workBytes;

  try {
    while (!state_->ready) {
      if (stop.stop_requested()) {
        state_->error = SourceError::CANCELLED;
        return std::unexpected(SourceError::CANCELLED);
      }

      state_->step(stop);
    }

    return MixedProjectionStep{MixedProjectionState::READY, state_->frame};
  } catch (const QuantumComplete &) {
    return MixedProjectionStep{};
  } catch (const ProjectionFailure &failure) {
    state_->error = failure.error;
  } catch (const std::bad_alloc &) {
    state_->error = SourceError::NO_MEMORY;
  } catch (...) {
    state_->error = SourceError::CALLBACK_FAILED;
  }

  return std::unexpected(*state_->error);
}
} // namespace portals::detail

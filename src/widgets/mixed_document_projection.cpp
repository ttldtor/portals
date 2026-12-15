// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include "mixed_document_projection.hpp"

#include <algorithm>
#include <array>
#include <cmath>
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

struct ParagraphUnit {
  GraphemeText text;
  std::uint64_t begin;
  std::uint64_t end;
  Attributes attributes;
  bool space;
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

bool validPresentation(const MixedProjectionIntent &intent) noexcept {
  const auto &presentation = intent.presentation;
  const auto count = presentation.columnCount;
  const auto gap = presentation.columnGapCells;
  const auto physical = presentation.viewport;

  if ((count != 1 && count != 2) || gap < 0) {
    return false;
  }

  if (physical.width == 0 && physical.height == 0) {
    return count == 1 && gap == 0;
  }

  if (physical.width <= 0 || physical.height <= 0 ||
      static_cast<std::int64_t>(physical.height) * count != intent.viewport.height) {
    return false;
  }

  if (count == 1) {
    return gap == 0 && physical.width == intent.viewport.width;
  }

  return physical.width > gap && (physical.width - gap) / 2 == intent.viewport.width;
}

MixedAnchor blockAnchor(const MixedFragment &fragment, ModelResource resource, std::uint64_t revision) {
  return std::visit(
    [&](const auto &value) -> MixedAnchor {
      if constexpr (std::same_as<std::remove_cvref_t<decltype(value)>, MixedTextFragment>) {
        return {resource, revision, MixedTextPosition{value.block, 0}};
      } else {
        return {resource, revision, MixedImagePosition{value.block, 0}};
      }
    },
    fragment);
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
  MixedReadRequest scanRequest;
  std::thread::id creator;
  std::optional<SourceError> error;
  bool ready{};
  bool locating{};
  bool replay{};
  bool clamped{};
  bool global{};
  bool scoped{};
  bool bootstrapTail{};
  bool chooseTail{};
  bool tailMode{};
  bool measuring{};
  bool exactSeek{};
  std::optional<MixedAnchor> seed;
  std::optional<MixedBlockContext> seedContext;
  std::optional<MixedAnchor> expectedLast;
  std::optional<MixedAnchor> nextBoundary;
  std::optional<MixedAnchor> currentBlockStart;
  std::uint64_t currentBlockRow{};
  std::uint64_t neededRows{};
  std::uint8_t originPhase{};
  std::optional<MixedAnchor> predecessorCheckpoint;
  std::uint64_t predecessorPower{1};
  std::uint64_t predecessorDistance{};
  std::optional<MixedAnchor> seek;
  std::uint64_t targetRow{};
  std::optional<std::uint64_t> relativeBaseRow;
  std::optional<std::uint64_t> knownEndRow;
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
  MixedParagraphFormat format;
  bool firstLine{true};
  std::int32_t leftInset{};
  std::int32_t rightInset{};
  std::int32_t firstInset{};
  std::uint32_t beforeRows{};
  std::uint32_t afterRows{};
  bool contentFinished{};
  std::vector<ParagraphUnit> units;
  std::size_t unitBytes{};
  std::int32_t unitCells{};
  std::vector<MixedProjectionMap> maps;
  bool wrapSpaces{};
  std::uint32_t tabColumn{};
  std::uint32_t tabRemaining{};
  bool tabActive{};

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
    return !locating && !measuring && (tailMode || row >= targetRow);
  }

  void prepareRowOrigin() {
    if (!recording()) {
      return;
    }

    if (!originPhase) {
      spend(sizeof(MixedProjectionOrigin));
      originPhase = 1;
    }

    if (originPhase == 1) {
      // Prepay the second tail erase separately so a formerly full-quantum row remains admissible.
      spend(tailMode ? frame->rowOrigins.size() : 0);
      originPhase = 2;
    }
  }

  void observePredecessor(const MixedAnchor &anchor) {
    if (!predecessorCheckpoint) {
      predecessorCheckpoint = anchor;

      return;
    }

    if (*predecessorCheckpoint == anchor) {
      fail(SourceError::CURSOR_CYCLE);
    }

    if (++predecessorDistance == predecessorPower) {
      predecessorCheckpoint = anchor;
      predecessorDistance = 0;

      if (predecessorPower > std::numeric_limits<std::uint64_t>::max() / 2) {
        fail(SourceError::POSITION_EXHAUSTED);
      }

      predecessorPower *= 2;
    }
  }

  void restart(std::optional<MixedAnchor> start) {
    seed = start;
    seedContext.reset();
    scanRequest = frame->intent.request;
    scanRequest.reveal = start;
    replay = true;
  }

  void fallback() {
    if (!source->hasGlobalOrigin()) {
      fail(SourceError::UNSUPPORTED);
    }

    scoped = bootstrapTail = chooseTail = measuring = false;
    global = true;
    expectedLast.reset();
    nextBoundary.reset();
    tailMode = frame->intent.tail;
    exactSeek = frame->intent.origin.has_value() && !tailMode;
    if (!seek) {
      seek = frame->intent.request.reveal ? frame->intent.request.reveal : frame->intent.anchor;
    }

    locating = !tailMode && (exactSeek || seek.has_value());
    targetRow = frame->intent.absoluteTopRow.value_or(0);
    clamped = false;
    relativeBaseRow.reset();
    knownEndRow.reset();
    restart({});
  }

  void prepend() {
    if (!seedContext) {
      fallback();

      return;
    }

    if (!seedContext->previousBlockStart) {
      // The provider proves that no earlier block exists: clamp at this local origin.
      measuring = locating = false;
      targetRow = 0;
      restart(seed);

      return;
    }

    const auto predecessor = *seedContext->previousBlockStart;

    observePredecessor(predecessor);
    nextBoundary = seed;
    measuring = true;
    locating = false;
    restart(predecessor);
  }

  bool enterBlock(const MixedAnchor &start) {
    if (measuring && nextBoundary && currentBlockStart) {
      if (start != *nextBoundary) {
        fail(SourceError::INVALID_REPLY);
      }

      // Each newly prepended block is measured only once. The known suffix is replayed only at the end.
      if (row >= neededRows) {
        targetRow = row - neededRows;
        measuring = false;
        nextBoundary.reset();
        restart(seed);
      } else {
        neededRows -= row;
        prepend();
      }

      return false;
    }

    currentBlockStart = start;
    currentBlockRow = row;

    if (locating && exactSeek && start == frame->intent.origin->blockStart) {
      locate(addPosition(row, frame->intent.origin->rowWithinBlock));

      return false;
    }

    return true;
  }

  void locate(std::uint64_t at) {
    const auto delta = frame->intent.rowDelta;

    if (delta >= 0) {
      relativeBaseRow = at;
      targetRow = addPosition(at, static_cast<std::uint64_t>(delta));
    } else {
      const auto before = static_cast<std::uint64_t>(-(delta + 1)) + 1;

      if (!global && before > at) {
        neededRows = before - at;
        prepend();

        return;
      }

      targetRow = before > at ? 0 : at - before;
    }

    locating = false;
    replay = true;
  }

  void resetScan() {
    spend(addSize(addSize(frame->rows.size(), units.size()), 1));
    page = {};
    read = scanRequest;
    read.limits = readLimits;
    fragment = byte = span = 0;
    fragmentStarted = pageRead = false;
    haveCycleCheckpoint = false;
    cyclePower = 1;
    cycleDistance = 0;
    row = 0;
    currentBlockStart.reset();
    currentBlockRow = 0;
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
    units.clear();
    unitBytes = 0;
    unitCells = 0;
    maps.clear();
    beforeRows = afterRows = tabColumn = tabRemaining = 0;
    tabActive = false;
    firstLine = true;
    contentFinished = wrapSpaces = false;
    image.reset();
    frame->rows.clear();
    frame->rowOrigins.clear();
    originPhase = 0;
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
      frame->globalTopRow = tailMode ? row - frame->rows.size() : targetRow;
    }

    ready = true;
    page = {};
  }

  void append(MixedProjectionRow value) {
    const auto height = static_cast<std::size_t>(frame->intent.viewport.height);

    if (tailMode && frame->rows.size() == height) {
      if (global && frame->intent.presentation.columnCount == 2) {
        // A proven document origin lets End retain the last aligned spread,
        // including a partial final spread, instead of backfilling older rows.
        frame->rows.clear();
        frame->rowOrigins.clear();
        payload = 0;
      } else {
        payload -= rowBytes(frame->rows.front());
        frame->rows.erase(frame->rows.begin());
        frame->rowOrigins.erase(frame->rowOrigins.begin());
      }
    }

    const auto bytes = rowBytes(value);

    if (bytes > config.maxFrameBytes - payload) {
      fail(SourceError::PAGE_TOO_LARGE);
    }

    payload += bytes;
    frame->rowOrigins.push_back({*currentBlockStart, row - currentBlockRow});
    frame->rows.push_back(std::move(value));
    originPhase = 0;
  }

  void advanceRow() {
    row = addPosition(row, 1);

    if (!tailMode && !locating && !measuring &&
        frame->rows.size() == static_cast<std::size_t>(frame->intent.viewport.height)) {
      finish(knownEndRow && row == *knownEndRow);
    }
  }

  bool formatted() const noexcept {
    return format.wrap != MixedParagraphWrap::GRAPHEME;
  }

  std::int32_t paragraphLeft() const noexcept {
    return firstLine ? firstInset : leftInset;
  }

  std::int32_t paragraphWidth() const noexcept {
    return frame->intent.viewport.width - paragraphLeft() - rightInset;
  }

  void startParagraph(const MixedParagraphFormat &value) {
    format = value;
    firstLine = true;
    contentFinished = wrapSpaces = false;
    units.clear();
    unitBytes = 0;
    unitCells = 0;
    tabColumn = tabRemaining = 0;
    tabActive = false;

    const auto columns = frame->intent.viewport.width;
    const auto cells = [columns](double fraction) {
      return static_cast<std::int32_t>(std::llround(std::clamp(fraction, -1.0, 1.0) * columns));
    };

    leftInset = std::max(0, cells(format.leftInset));
    rightInset = std::max(0, cells(format.rightInset));

    const auto available = columns - std::min(2, columns);
    const auto total = static_cast<std::int64_t>(leftInset) + rightInset;

    if (total > available) {
      leftInset = static_cast<std::int32_t>(static_cast<std::int64_t>(leftInset) * available / total);
      rightInset = available - leftInset;
    }

    firstInset = static_cast<std::int32_t>(std::clamp<std::int64_t>(
      static_cast<std::int64_t>(leftInset) + cells(format.firstLineIndent), 0, available - rightInset));

    const auto spacing = [&](double requested) {
      return static_cast<std::uint32_t>(
        std::llround(std::clamp(requested, 0.0, static_cast<double>(source->maxParagraphSpacingRows()))));
    };

    beforeRows = spacing(format.spaceBefore);
    afterRows = spacing(format.spaceAfter);
  }

  void spacingRow(std::uint64_t offset) {
    prepareRowOrigin();
    spend(addSize(1, tailMode ? frame->rows.size() : 0));

    if (recording()) {
      auto empty = GraphemeText::from({}, frame->intent.width);

      append(MixedProjectionTextRow{*block, offset, offset, std::move(*empty), {}, {}});
    }

    advanceRow();
  }

  void emitParagraphRow(std::uint64_t end, bool final, bool wordBoundary = false, bool includeEnd = false) {
    prepareRowOrigin();

    auto cost = addSize(1, addSize(multiplySize(unitBytes, 2), multiplySize(units.size(), 4)));

    cost = addSize(cost, multiplySize(static_cast<std::size_t>(paragraphWidth()), 2));

    if (tailMode && recording()) {
      cost = addSize(cost, frame->rows.size());
    }

    // The complete bounded transform is atomic; a retry pays it once, before scanning or moving the row.
    spend(cost);

    std::size_t fit{};
    std::size_t lastSpace = units.size();
    std::int32_t fitted{};

    while (fit < units.size() && units[fit].text.measure() <= paragraphWidth() - fitted) {
      if (units[fit].space) {
        lastSpace = fit;
      }

      fitted += units[fit].text.measure();
      ++fit;
    }

    if (!fit && !units.empty()) {
      fail(SourceError::INVALID_REPLY);
    }

    auto take = fit;
    auto drop = fit;

    if (format.wrap == MixedParagraphWrap::WORD) {
      const bool overflow = fit < units.size() || !final;
      const bool nextWord = fit == units.size() || !units[fit].space;

      if (overflow && !wordBoundary && nextWord && lastSpace != units.size()) {
        take = lastSpace;
        drop = lastSpace + 1;
      }

      while (take && units[take - 1].space) {
        --take;
      }

      while (drop < units.size() && units[drop].space) {
        ++drop;
      }
    }

    const auto sourceEnd = drop < units.size() ? units[drop].begin : end;
    const bool last = final && drop == units.size();

    if (locating && !exactSeek) {
      if (const auto *mark = std::get_if<MixedTextPosition>(&seek->position);
          mark && mark->block == *block && mark->byteOffset >= lineBegin &&
          (mark->byteOffset < sourceEnd || (includeEnd && last && mark->byteOffset == sourceEnd))) {
        locate(row);
        return;
      }
    }

    if (recording()) {
      line.clear();
      runs.clear();
      maps.clear();

      std::int32_t width{};
      std::size_t gaps{};

      for (std::size_t index = 0; index != take; ++index) {
        width += units[index].text.measure();

        if (index && index + 1 < take && units[index].space && !units[index - 1].space) {
          ++gaps;
        }
      }

      auto extra = paragraphWidth() - width;
      auto x = paragraphLeft();

      if (format.alignment == MixedParagraphAlignment::CENTER) {
        x += extra / 2;
      } else if (format.alignment == MixedParagraphAlignment::RIGHT) {
        x += extra;
      }

      if (last || format.wrap != MixedParagraphWrap::WORD || format.alignment != MixedParagraphAlignment::JUSTIFY) {
        gaps = 0;
      }

      std::size_t clusterIndex{};
      const auto appendPart = [&](std::string_view bytes, std::size_t count, std::int32_t cells,
                                  const ParagraphUnit &unit) {
        if (bytes.size() > config.maxFrameBytes - line.size()) {
          fail(SourceError::PAGE_TOO_LARGE);
        }

        const auto begin = line.size();

        line.append(bytes);
        maps.push_back({begin, line.size(), unit.begin, unit.end});

        if (!runs.empty() && runs.back().style == unit.attributes.style && runs.back().link == unit.attributes.link) {
          runs.back().count += count;
        } else {
          runs.push_back({x, clusterIndex, count, unit.attributes.style, unit.attributes.link});
        }

        clusterIndex += count;
        x += cells;
      };

      for (std::size_t index = 0; index != take; ++index) {
        const auto &unit = units[index];

        appendPart(unit.text.bytes(), unit.text.graphemes().size(), unit.text.measure(), unit);

        if (gaps && index && index + 1 < take && unit.space && !units[index - 1].space) {
          const auto added = extra / static_cast<std::int32_t>(gaps);

          extra -= added;
          --gaps;

          if (added) {
            // Bounded by the actual viewport width; this scratch is part of the precharged row envelope.
            const std::string spaces(static_cast<std::size_t>(added), ' ');

            appendPart(spaces, static_cast<std::size_t>(added), added, unit);
          }
        }
      }

      auto text = GraphemeText::from(line, frame->intent.width,
                                     {config.maxFrameBytes, config.maxClusterBytes,
                                      static_cast<std::size_t>(frame->intent.viewport.width),
                                      static_cast<std::size_t>(frame->intent.viewport.width)});

      if (!text) {
        fail(SourceError::INVALID_REPLY);
      }

      append(MixedProjectionTextRow{*block, lineBegin, sourceEnd, std::move(*text), runs, maps, format.rowBackground});
      line.clear();
      runs.clear();
      maps.clear();
    }

    units.erase(units.begin(), units.begin() + static_cast<std::ptrdiff_t>(drop));
    unitBytes = 0;
    unitCells = 0;

    for (const auto &unit : units) {
      unitBytes += unit.text.bytes().size();
      unitCells += unit.text.measure();
    }

    lineBegin = sourceEnd;
    lineEnd = units.empty() ? sourceEnd : units.back().end;
    firstLine = false;
    touched = !units.empty();
    blockHadRows = true;
    advanceRow();
  }

  void emitLine(std::uint64_t end) {
    if (formatted()) {
      emitParagraphRow(end, true);
      return;
    }

    const bool keep = recording();
    prepareRowOrigin();
    auto cost = std::size_t{1};

    if (keep) {
      cost = addSize(cost, addSize(multiplySize(line.size(), 2), runs.size()));

      if (paragraphLeft() || (format.alignment != MixedParagraphAlignment::LEFT && paragraphWidth() != column)) {
        cost = addSize(cost, runs.size());
      }

      if (tailMode) {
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
      auto shifted = runs;
      auto offset = paragraphLeft();
      const auto extra = paragraphWidth() - column;

      if (format.alignment == MixedParagraphAlignment::CENTER) {
        offset += extra / 2;
      } else if (format.alignment == MixedParagraphAlignment::RIGHT) {
        offset += extra;
      }

      if (offset) {
        for (auto &run : shifted) {
          run.column += offset;
        }
      }

      append(
        MixedProjectionTextRow{*block, lineBegin, end, std::move(*text), std::move(shifted), {}, format.rowBackground});
    }

    line.clear();
    runs.clear();
    column = 0;
    graphemes = 0;
    touched = false;
    lineBegin = lineEnd = end;
    blockHadRows = true;
    firstLine = false;
    advanceRow();
  }

  void clearCluster() {
    cluster.clear();
    clusterScalars = 0;
    measured.reset();
  }

  void flushParagraphCluster() {
    if (locating && !exactSeek) {
      if (const auto *mark = std::get_if<MixedTextPosition>(&seek->position);
          mark && mark->block == *block && mark->byteOffset > clusterBegin && mark->byteOffset < clusterEnd) {
        fail(SourceError::INVALID_CURSOR);
      }
    }

    const bool space = measured->bytes() == " ";
    const auto cells = measured->measure();

    if (format.wrap == MixedParagraphWrap::WORD) {
      if (wrapSpaces && !space) {
        emitParagraphRow(clusterBegin, false, true);

        if (ready || replay) {
          return;
        }

        wrapSpaces = false;
      }

      if (space && (wrapSpaces || units.empty())) {
        spend(1);
        lineEnd = clusterEnd;
        touched = true;
        clearCluster();
        return;
      }
    }

    if (cells > paragraphWidth() - unitCells) {
      if (space && format.wrap == MixedParagraphWrap::WORD) {
        spend(1);
        wrapSpaces = true;
        lineEnd = clusterEnd;
        clearCluster();
        return;
      }

      emitParagraphRow(clusterBegin, false);

      if (ready || replay || cells > paragraphWidth() - unitCells) {
        return;
      }
    }

    if (measured->bytes().size() > config.maxFrameBytes - unitBytes ||
        units.size() == static_cast<std::size_t>(frame->intent.viewport.width)) {
      fail(SourceError::PAGE_TOO_LARGE);
    }

    spend(addSize(measured->bytes().size(), 1));
    unitBytes += measured->bytes().size();
    unitCells += cells;
    units.push_back({std::move(*measured), clusterBegin, clusterEnd, clusterAttributes, space});
    lineEnd = clusterEnd;
    touched = true;

    if (format.wrap == MixedParagraphWrap::PREFORMATTED) {
      tabColumn = static_cast<std::uint32_t>((static_cast<std::uint64_t>(tabColumn) + cells) % format.tabColumns);
    }

    clearCluster();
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
          text->measure() > paragraphWidth()) {
        text = GraphemeText::from("?", frame->intent.width);
      }

      measured = std::move(*text);
    }

    if (formatted()) {
      flushParagraphCluster();
      return;
    }

    const auto cells = measured->measure();

    if (column && cells > paragraphWidth() - column) {
      emitLine(clusterBegin);

      if (ready) {
        return;
      }
    }

    if (locating && !exactSeek) {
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
    clearCluster();
  }

  void consumeTab() {
    flushCluster();

    if (ready || replay || !cluster.empty()) {
      return;
    }

    if (!tabActive) {
      spend(1);
      tabRemaining = format.tabColumns - tabColumn;
      tabActive = true;
    }

    if (unitCells == paragraphWidth()) {
      emitParagraphRow(scalarOffset + scalarSize, false, true);

      if (ready || replay) {
        return;
      }
    }

    spend(3);

    auto space = GraphemeText::from(" ", frame->intent.width);

    if (unitBytes == config.maxFrameBytes || units.size() == static_cast<std::size_t>(frame->intent.viewport.width)) {
      fail(SourceError::PAGE_TOO_LARGE);
    }

    if (units.empty()) {
      lineBegin = std::min(lineBegin, scalarOffset);
    }

    units.push_back({std::move(*space), scalarOffset, scalarOffset + scalarSize, scalarAttributes, true});
    ++unitBytes;
    ++unitCells;
    lineEnd = scalarOffset + scalarSize;
    touched = true;
    tabColumn = (tabColumn + 1) % format.tabColumns;

    if (!--tabRemaining) {
      tabActive = false;
      decoded = boundaryKnown = false;
      scalarSize = scalarExpected = 0;
      havePrevious = false;
      graphemeState = 0;
    }
  }

  void consumeScalar() {
    if (pendingCR) {
      const bool pair = scalar == U'\n';

      if (!crValidated) {
        spend(1);

        if (pair) {
          if (format.spanPolicy == MixedSpanPolicy::STRICT_BOUNDARIES &&
              (scalarBoundary || scalarAttributes != crAttributes)) {
            fail(SourceError::INVALID_REPLY);
          }

          if (locating && !exactSeek) {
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

      if (formatted() && !units.empty()) {
        return;
      }

      pendingCR = false;
      crValidated = false;

      if (pair) {
        decoded = boundaryKnown = false;
        scalarSize = scalarExpected = 0;
      }

      tabColumn = 0;

      return;
    }

    if (scalar == U'\r' || scalar == U'\n') {
      flushCluster();

      if (ready || replay || !cluster.empty()) {
        return;
      }

      if (locating && !exactSeek) {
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

        if (formatted() && !units.empty()) {
          return;
        }

        tabColumn = 0;
      }

      havePrevious = false;
      graphemeState = 0;
      decoded = boundaryKnown = false;
      scalarSize = scalarExpected = 0;

      return;
    }

    if (scalar == U'\t' && format.wrap == MixedParagraphWrap::PREFORMATTED) {
      consumeTab();
      return;
    }

    if (!boundaryKnown) {
      spend(1);
      followingGraphemeState = graphemeState;
      scalarBreak = havePrevious && utf8proc_grapheme_break_stateful(previous, static_cast<std::int32_t>(scalar),
                                                                     &followingGraphemeState);
      boundaryKnown = true;

      if (format.spanPolicy == MixedSpanPolicy::STRICT_BOUNDARIES && !scalarBreak && !cluster.empty() &&
          (scalarBoundary || scalarAttributes != clusterAttributes)) {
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
    if (contentFinished) {
      if (afterRows) {
        spacingRow(nextByte);
        --afterRows;
        return;
      }

      block.reset();
      nextByte = 0;
      blockHadRows = pendingCR = crValidated = false;
      havePrevious = false;
      graphemeState = 0;
      return;
    }

    if (scalarSize) {
      fail(SourceError::INVALID_REPLY);
    }

    if (pendingCR) {
      emitLine(crOffset + 1);

      if (formatted() && !units.empty()) {
        return;
      }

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

    if (formatted()) {
      if (locating && !exactSeek && format.wrap == MixedParagraphWrap::WORD && units.empty() && !touched &&
          blockHadRows) {
        if (const auto *mark = std::get_if<MixedTextPosition>(&seek->position);
            mark && mark->block == *block && mark->byteOffset == nextByte) {
          locate(row ? row - 1 : 0);
          return;
        }
      }

      if (!units.empty() || !blockHadRows || format.wrap == MixedParagraphWrap::PREFORMATTED || touched) {
        emitParagraphRow(nextByte, true, false, true);

        if (replay || !units.empty()) {
          return;
        }
      }

      contentFinished = true;
      return;
    }

    if (locating && !exactSeek) {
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

    contentFinished = true;
  }

  void startImage(const MixedImageFragment &value) {
    if (block) {
      fail(SourceError::INVALID_REPLY);
    }

    const MixedAnchor start{frame->intent.request.resource, frame->intent.request.revision.dataRevision,
                            MixedImagePosition{value.block, 0}};

    if (!enterBlock(start)) {
      return;
    }

    const auto metrics = frame->intent.geometry.units_per_cell;
    const auto extent = value.image.extent();

    if (metrics.width <= 0 || metrics.height <= 0 || !frame->intent.geometry.revision ||
        value.image.id().domain != frame->intent.geometry.resource_domain || extent.width <= 0 || extent.height <= 0 ||
        (frame->intent.geometry.provenance != RasterGeometryProvenance::NEGOTIATED &&
         frame->intent.geometry.provenance != RasterGeometryProvenance::EXPLICIT_OVERRIDE)) {
      fail(SourceError::UNSUPPORTED);
    }

    const auto viewportWidth =
      static_cast<std::uint64_t>(frame->intent.viewport.width) * static_cast<std::uint64_t>(metrics.width);

    // Canvas also represents the focus gutter and the content clip in signed graphics coordinates.
    if (viewportWidth + static_cast<std::uint64_t>(metrics.width) >
        static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max())) {
      fail(SourceError::PAGE_TOO_LARGE);
    }

    auto width = viewportWidth;

    if (config.imageMaxWidth) {
      width = std::min(width, static_cast<std::uint64_t>(config.imageMaxWidth));
    }

    if (!config.imageUpscale) {
      width = std::min(width, static_cast<std::uint64_t>(extent.width));
    }

    const auto left = config.imageCentered ? (viewportWidth - width) / 2 : 0;

    const auto height =
      (width * static_cast<std::uint64_t>(extent.height) + static_cast<std::uint64_t>(extent.width) - 1) /
      static_cast<std::uint64_t>(extent.width);

    if (!height || height > static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max())) {
      fail(SourceError::PAGE_TOO_LARGE);
    }

    const auto rows =
      (height + static_cast<std::uint64_t>(metrics.height) - 1) / static_cast<std::uint64_t>(metrics.height);

    image = MixedProjectionImageRow{
      value.block, value.image, {static_cast<std::int32_t>(width), static_cast<std::int32_t>(height)},
      0,           rows,        static_cast<std::int32_t>(left)};
  }

  void imageRow() {
    if (locating && !exactSeek) {
      if (const auto *mark = std::get_if<MixedImagePosition>(&seek->position); mark && mark->block == image->block) {
        spend(1);

        const auto within =
          std::min(image->totalRows - 1, image->totalRows * mark->fraction / MixedImagePosition::IMAGE_END);

        locate(addPosition(row, within));
        return;
      }
    }

    const bool keep = recording();
    prepareRowOrigin();
    auto cost = std::size_t{1};

    if (keep && tailMode) {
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

    if (measuring) {
      fail(next.edge == SourceEdge::TEMPORARY_TAIL ? SourceError::WOULD_BLOCK : SourceError::INVALID_REPLY);
    }

    if (scoped && next.edge == SourceEdge::FINAL_END && expectedLast && currentBlockStart != expectedLast) {
      fail(SourceError::INVALID_REPLY);
    }

    const auto height = static_cast<std::uint64_t>(frame->intent.viewport.height);

    const bool columns = frame->intent.presentation.columnCount == 2;

    if (scoped && next.edge == SourceEdge::FINAL_END && row < height &&
        (tailMode || (!columns && frame->rows.size() < height)) && seedContext && seedContext->previousBlockStart) {
      neededRows = height - row;
      tailMode = true;
      prepend();

      return;
    }

    if (columns && !clamped && !tailMode && next.edge == SourceEdge::FINAL_END && row && frame->rows.empty()) {
      // Filling a previous frame does not itself prove EOF. A following request
      // can land exactly beyond the source; retain that nonempty base, then
      // publish the definitive end observation instead of an empty replacement.
      knownEndRow = row;
      targetRow = relativeBaseRow.value_or(((row - 1) / height) * height);
      clamped = true;
      replay = true;

      return;
    }

    // The one-column viewport retains its existing last-full-window policy.
    if (!columns && !clamped && !tailMode && next.edge == SourceEdge::FINAL_END && row && frame->rows.size() < height &&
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
      if ((scoped || bootstrapTail) && loaded.error() == SourceError::UNSUPPORTED) {
        fallback();

        return;
      }

      fail(loaded.error());
    }

    page = std::move(*loaded);
    fragment = byte = span = 0;
    fragmentStarted = false;

    if (!pageRead) {
      pageRead = true;

      if (bootstrapTail) {
        bootstrapTail = false;

        if (page.fragments().empty()) {
          if (page.continuation().edge != SourceEdge::FINAL_END) {
            fail(SourceError::NO_PROGRESS);
          }

          finish(true);

          return;
        }

        chooseTail = scoped = true;
        global = false;
        restart(blockAnchor(page.fragments().front(), frame->intent.request.resource,
                            frame->intent.request.revision.dataRevision));

        return;
      }

      if (!scoped && frame->intent.request.reveal && read.reveal && page.blockContext()) {
        const auto resolved = page.revealedAnchor();

        if (!resolved || page.fragments().empty()) {
          fail(SourceError::INVALID_REPLY);
        }

        auto start = *resolved;

        std::visit(
          [](auto &position) {
            if constexpr (std::same_as<std::remove_cvref_t<decltype(position)>, MixedTextPosition>) {
              position.byteOffset = 0;
            } else {
              position.fraction = 0;
            }
          },
          start.position);

        seed = blockAnchor(page.fragments().front(), frame->intent.request.resource,
                           frame->intent.request.revision.dataRevision);

        if (*seed != start) {
          fail(SourceError::INVALID_REPLY);
        }

        // Keep the requested logical mark distinct from the block entry used for finite-EOF backfill.
        seek = *resolved;
        scoped = true;
        observePredecessor(*seed);
      }

      if (scoped) {
        seedContext = page.blockContext();

        if (!seedContext) {
          fallback();

          return;
        }

        if (!seed || page.fragments().empty() ||
            blockAnchor(page.fragments().front(), frame->intent.request.resource,
                        frame->intent.request.revision.dataRevision) != *seed ||
            (expectedLast && seedContext->lastBlockStart != *expectedLast)) {
          fail(SourceError::INVALID_REPLY);
        }

        expectedLast = seedContext->lastBlockStart;

        if (chooseTail) {
          chooseTail = false;
          observePredecessor(*expectedLast);
          restart(expectedLast);

          return;
        }
      }

      if (!exactSeek && !scoped) {
        if (const auto resolved = page.revealedAnchor()) {
          seek = resolved;
        }
      }
    }
  }

  void step(std::stop_token stop) {
    if (replay) {
      resetScan();
    }

    if (block && beforeRows) {
      spacingRow(0);
      --beforeRows;
      return;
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
        startParagraph(text.format);

        const MixedAnchor start{frame->intent.request.resource, frame->intent.request.revision.dataRevision,
                                MixedTextPosition{text.block, 0}};

        if (!enterBlock(start)) {
          return;
        }
      } else if (*block != text.block || text.offset != nextByte || format != text.format) {
        fail(SourceError::INVALID_REPLY);
      }

      fragmentStarted = true;
      byte = span = 0;

      if (beforeRows) {
        return;
      }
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
        !config.maxFrameBytes || !config.maxClusterBytes || !config.workBytes || config.imageMaxWidth < 0 ||
        intent.request.resource != source->resource() || !intent.request.revision.dataRevision ||
        !intent.request.generation || (intent.anchor && intent.absoluteTopRow) ||
        (intent.request.reveal && intent.absoluteTopRow) ||
        (intent.rowDelta && !intent.anchor && !intent.request.reveal && !intent.origin) ||
        (intent.origin && (intent.absoluteTopRow || intent.request.reveal || intent.tail)) ||
        (intent.tail && (intent.anchor || intent.request.reveal || intent.absoluteTopRow || intent.rowDelta)) ||
        (intent.width.ambiguous != AmbiguousWidth::NARROW && intent.width.ambiguous != AmbiguousWidth::WIDE) ||
        (intent.width.emoji != EmojiWidth::ONE && intent.width.emoji != EmojiWidth::TWO)) {
      return std::unexpected(SourceError::INVALID_ARGUMENT);
    }

    if (!validPresentation(intent)) {
      return std::unexpected(SourceError::INVALID_ARGUMENT);
    }

    const auto &presentation = intent.presentation;
    const bool captured = presentation.viewport.width != 0 || presentation.viewport.height != 0;
    const auto cells =
      multiplySize(static_cast<std::size_t>(intent.viewport.width), static_cast<std::size_t>(intent.viewport.height));
    const auto physicalCells = captured ? multiplySize(static_cast<std::size_t>(presentation.viewport.width),
                                                       static_cast<std::size_t>(presentation.viewport.height))
                                        : cells;

    if (cells > config.maxFrameCells || physicalCells > config.maxFrameCells) {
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

    if (intent.origin && (intent.origin->blockStart.resource != source->resource() ||
                          intent.origin->blockStart.revision != intent.request.revision.dataRevision)) {
      return std::unexpected(SourceError::REVISION_CHANGED);
    }

    if (!source->hasGlobalOrigin() &&
        (intent.absoluteTopRow || (intent.anchor && !intent.request.reveal && !intent.origin))) {
      return std::unexpected(SourceError::UNSUPPORTED);
    }

    if (intent.request.start.kind != SourceAnchorKind::ENTRY && !intent.request.reveal) {
      return std::unexpected(SourceError::UNSUPPORTED);
    }

    const auto height = static_cast<std::size_t>(intent.viewport.height);
    const auto frameBytes =
      addSize(METADATA_ALLOWANCE,
              addSize(multiplySize(config.maxFrameBytes, 2),
                      addSize(multiplySize(cells, sizeof(Grapheme) * 2 + sizeof(MixedProjectionRun) * 2 +
                                                    sizeof(MixedProjectionMap) * 2 + 16),
                              multiplySize(height, (sizeof(MixedProjectionRow) + sizeof(MixedProjectionOrigin)) * 2))));
    const auto workBytes = addSize(
      METADATA_ALLOWANCE, addSize(multiplySize(config.maxClusterBytes, 32),
                                  addSize(multiplySize(config.maxFrameBytes, 6),
                                          multiplySize(static_cast<std::size_t>(intent.viewport.width) + 1,
                                                       sizeof(MixedProjectionRun) * 2 + sizeof(MixedProjectionMap) * 2 +
                                                         sizeof(ParagraphUnit) * 2 + sizeof(Grapheme) * 2))));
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
    frame->config = config;
    frame->rows.reserve(height);
    frame->rowOrigins.reserve(height);

    auto state = std::make_unique<State>();

    state->credit = std::move(*credit);
    state->source = std::move(source);
    state->config = config;
    state->frame = std::move(frame);
    state->read = intent.request;
    state->scanRequest = intent.request;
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
    state->tailMode = intent.tail;
    // Aligned End needs a proven global row phase. Sources without that proof
    // keep the existing bounded predecessor-context tail path.
    state->bootstrapTail = intent.tail && !(intent.presentation.columnCount == 2 && state->global);

    if (intent.origin) {
      state->scoped = state->exactSeek = state->locating = true;
      state->global = false;
      state->seed = intent.origin->blockStart;
      state->scanRequest.reveal = state->seed;
      state->read.reveal = state->seed;
      state->observePredecessor(*state->seed);
    }
    state->targetRow = intent.absoluteTopRow.value_or(0);
    state->cluster.reserve(multiplySize(config.maxClusterBytes, 6));
    state->line.reserve(config.maxFrameBytes);
    state->runs.reserve(static_cast<std::size_t>(intent.viewport.width));
    state->units.reserve(static_cast<std::size_t>(intent.viewport.width) + 1);
    state->maps.reserve(static_cast<std::size_t>(intent.viewport.width) + 1);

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

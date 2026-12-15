// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include "code_document_storage.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <limits>
#include <utility>

namespace portals::detail {
namespace {
using LineRecord = std::array<std::byte, CodeLineIndex::RECORD_BYTES>;
inline constexpr std::size_t LINE_START_BYTES = sizeof(std::uint64_t);
inline constexpr std::size_t STATE_OFFSET = LINE_START_BYTES;
inline constexpr std::size_t LEVEL_OFFSET = STATE_OFFSET + sizeof(std::uint32_t);

template <class T> T readUnsigned(std::span<const std::byte> bytes) noexcept {
  T value{};

  for (std::size_t index = 0; index < sizeof(T); ++index) {
    value |= static_cast<T>(std::to_integer<std::uint8_t>(bytes[index])) << (index * 8);
  }

  return value;
}

template <class T> void writeUnsigned(std::span<std::byte> bytes, T value) noexcept {
  for (std::size_t index = 0; index < sizeof(T); ++index) {
    bytes[index] = static_cast<std::byte>((value >> (index * 8)) & 0xff);
  }
}

std::expected<LineRecord, SourceError> readRecord(CodeScratchStore &store, std::uint64_t line) {
  // The committed count also proves multiplication and end-position safety.
  const auto available = store.read(0, {});

  if (!available) {
    return std::unexpected(available.error());
  }

  if (line >= store.size() / CodeLineIndex::RECORD_BYTES) {
    return std::unexpected(SourceError::INVALID_ARGUMENT);
  }

  LineRecord record{};
  const auto read = store.read(line * CodeLineIndex::RECORD_BYTES, record);

  if (!read) {
    return std::unexpected(read.error());
  }

  return record;
}

std::expected<std::int32_t, SourceError> readField(CodeScratchStore &store, std::uint64_t line,
                                                   std::size_t fieldOffset) {
  auto record = readRecord(store, line);

  if (!record) {
    return std::unexpected(record.error());
  }

  return std::bit_cast<std::int32_t>(readUnsigned<std::uint32_t>(std::span(*record).subspan(fieldOffset)));
}

std::expected<void, SourceError> writeField(CodeScratchStore &store, std::uint64_t line, std::size_t fieldOffset,
                                            std::int32_t value) {
  auto record = readRecord(store, line);

  if (!record) {
    return std::unexpected(record.error());
  }

  writeUnsigned(std::span(*record).subspan(fieldOffset), std::bit_cast<std::uint32_t>(value));

  return store.write(line * CodeLineIndex::RECORD_BYTES, *record);
}
} // namespace

CodeLineIndex::CodeLineIndex(std::shared_ptr<CodeScratchBudget> diskBudget, CodeScratchStore store) noexcept
    : diskBudget_(std::move(diskBudget)), store_(std::move(store)) {
}

std::expected<CodeLineIndex, SourceError> CodeLineIndex::create(std::shared_ptr<SourceBudget> budget,
                                                                std::shared_ptr<CodeScratchBudget> diskBudget,
                                                                CodeScratchOptions options) {
  auto store = CodeScratchStore::create(std::move(budget), diskBudget, options);

  if (!store) {
    return std::unexpected(store.error());
  }

  return CodeLineIndex(std::move(diskBudget), std::move(*store));
}

std::expected<void, SourceError> CodeLineIndex::appendStart(std::uint64_t offset) {
  const auto available = store_.read(0, {});

  if (!available) {
    return std::unexpected(available.error());
  }

  const auto count = lineCount();

  if (count == 0) {
    if (offset != 0) {
      return std::unexpected(SourceError::INVALID_ARGUMENT);
    }
  } else {
    const auto previous = lineStart(count - 1);

    if (!previous) {
      return std::unexpected(previous.error());
    }

    if (offset <= *previous) {
      return std::unexpected(SourceError::INVALID_ARGUMENT);
    }
  }

  const auto extent = store_.size();

  if (extent > std::numeric_limits<std::uint64_t>::max() - RECORD_BYTES || extent > diskBudget_->maxBytes() ||
      RECORD_BYTES > diskBudget_->maxBytes() - extent) {
    return std::unexpected(SourceError::PAGE_TOO_LARGE);
  }

  LineRecord record{};

  writeUnsigned(std::span(record), offset);
  writeUnsigned(std::span(record).subspan(LEVEL_OFFSET), std::bit_cast<std::uint32_t>(DEFAULT_LEVEL));

  return store_.write(extent, record);
}

std::uint64_t CodeLineIndex::lineCount() const noexcept {
  return store_.size() / RECORD_BYTES;
}

std::expected<std::uint64_t, SourceError> CodeLineIndex::lineForPosition(std::uint64_t position) {
  const auto available = store_.read(0, {});

  if (!available) {
    return std::unexpected(available.error());
  }

  auto first = std::uint64_t{0};
  auto last = lineCount();

  if (last == 0) {
    return std::unexpected(SourceError::ROW_NOT_FOUND);
  }

  while (first < last) {
    const auto middle = first + (last - first) / 2;
    const auto start = lineStart(middle);

    if (!start) {
      return std::unexpected(start.error());
    }

    if (*start <= position) {
      first = middle + 1;
    } else {
      last = middle;
    }
  }

  return first - 1;
}

std::expected<std::uint64_t, SourceError> CodeLineIndex::lineStart(std::uint64_t line) {
  auto record = readRecord(store_, line);

  if (!record) {
    return std::unexpected(record.error());
  }

  return readUnsigned<std::uint64_t>(*record);
}

std::expected<std::int32_t, SourceError> CodeLineIndex::state(std::uint64_t line) {
  return readField(store_, line, STATE_OFFSET);
}

std::expected<void, SourceError> CodeLineIndex::setState(std::uint64_t line, std::int32_t value) {
  return writeField(store_, line, STATE_OFFSET, value);
}

std::expected<std::int32_t, SourceError> CodeLineIndex::level(std::uint64_t line) {
  return readField(store_, line, LEVEL_OFFSET);
}

std::expected<void, SourceError> CodeLineIndex::setLevel(std::uint64_t line, std::int32_t value) {
  return writeField(store_, line, LEVEL_OFFSET, value);
}

std::expected<void, SourceError> CodeLineIndex::flush() {
  return store_.flush();
}

CodeStyleStore::CodeStyleStore(std::shared_ptr<CodeScratchBudget> diskBudget, CodeScratchStore store) noexcept
    : diskBudget_(std::move(diskBudget)), store_(std::move(store)) {
}

std::expected<CodeStyleStore, SourceError> CodeStyleStore::create(std::shared_ptr<SourceBudget> budget,
                                                                  std::shared_ptr<CodeScratchBudget> diskBudget,
                                                                  CodeScratchOptions options) {
  auto store = CodeScratchStore::create(std::move(budget), diskBudget, options);

  if (!store) {
    return std::unexpected(store.error());
  }

  return CodeStyleStore(std::move(diskBudget), std::move(*store));
}

std::uint64_t CodeStyleStore::size() const noexcept {
  return store_.size();
}

std::expected<void, SourceError> CodeStyleStore::validateExtent(std::uint64_t offset, std::uint64_t length) {
  const auto available = store_.read(0, {});

  if (!available) {
    return std::unexpected(available.error());
  }

  if (length > std::numeric_limits<std::uint64_t>::max() - offset) {
    return std::unexpected(SourceError::INVALID_ARGUMENT);
  }

  if (length != 0 && (offset + length > MAX_EXTENT_BYTES || offset + length > diskBudget_->maxBytes())) {
    return std::unexpected(SourceError::PAGE_TOO_LARGE);
  }

  return {};
}

std::expected<void, SourceError> CodeStyleStore::fillGap(std::uint64_t end, std::stop_token stop) {
  std::array<std::byte, TRANSFER_BYTES> zeros{};

  while (store_.size() < end) {
    if (stop.stop_requested()) {
      return std::unexpected(SourceError::CANCELLED);
    }

    const auto position = store_.size();
    const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(end - position, zeros.size()));
    const auto written = store_.write(position, std::span(zeros).first(count));

    if (!written) {
      return std::unexpected(written.error());
    }
  }

  return {};
}

std::expected<void, SourceError> CodeStyleStore::set(std::uint64_t offset, std::uint64_t length, std::uint8_t style,
                                                     std::stop_token stop) {
  const auto valid = validateExtent(offset, length);

  if (!valid) {
    return std::unexpected(valid.error());
  }

  if (stop.stop_requested()) {
    return std::unexpected(SourceError::CANCELLED);
  }

  if (length == 0) {
    return {};
  }

  const auto gap = fillGap(offset, stop);

  if (!gap) {
    return std::unexpected(gap.error());
  }

  std::array<std::byte, TRANSFER_BYTES> values;

  values.fill(static_cast<std::byte>(style));

  while (length != 0) {
    if (stop.stop_requested()) {
      return std::unexpected(SourceError::CANCELLED);
    }

    const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(length, values.size()));
    const auto written = store_.write(offset, std::span(values).first(count));

    if (!written) {
      return std::unexpected(written.error());
    }

    offset += count;
    length -= count;
  }

  return {};
}

std::expected<void, SourceError> CodeStyleStore::write(std::uint64_t offset, std::span<const std::byte> source,
                                                       std::stop_token stop) {
  const auto valid = validateExtent(offset, source.size());

  if (!valid) {
    return std::unexpected(valid.error());
  }

  if (stop.stop_requested()) {
    return std::unexpected(SourceError::CANCELLED);
  }

  if (source.empty()) {
    return {};
  }

  const auto gap = fillGap(offset, stop);

  if (!gap) {
    return std::unexpected(gap.error());
  }

  while (!source.empty()) {
    if (stop.stop_requested()) {
      return std::unexpected(SourceError::CANCELLED);
    }

    const auto count = std::min(source.size(), TRANSFER_BYTES);
    const auto written = store_.write(offset, source.first(count));

    if (!written) {
      return std::unexpected(written.error());
    }

    offset += count;
    source = source.subspan(count);
  }

  return {};
}

std::expected<void, SourceError> CodeStyleStore::read(std::uint64_t offset, std::span<std::byte> destination,
                                                      std::stop_token stop) {
  const auto available = store_.read(0, {});

  if (!available) {
    return std::unexpected(available.error());
  }

  if (destination.size() > std::numeric_limits<std::uint64_t>::max() - offset) {
    return std::unexpected(SourceError::INVALID_ARGUMENT);
  }

  if (stop.stop_requested()) {
    return std::unexpected(SourceError::CANCELLED);
  }

  while (!destination.empty()) {
    if (stop.stop_requested()) {
      return std::unexpected(SourceError::CANCELLED);
    }

    auto count = std::min(destination.size(), TRANSFER_BYTES);

    if (offset < store_.size()) {
      count = static_cast<std::size_t>(std::min<std::uint64_t>(count, store_.size() - offset));

      const auto read = store_.read(offset, destination.first(count));

      if (!read) {
        return std::unexpected(read.error());
      }
    } else {
      std::fill_n(destination.begin(), count, std::byte{0});
    }

    offset += count;
    destination = destination.subspan(count);
  }

  return {};
}

std::expected<std::uint8_t, SourceError> CodeStyleStore::styleAt(std::uint64_t offset) {
  const auto available = store_.read(0, {});

  if (!available) {
    return std::unexpected(available.error());
  }

  if (offset >= store_.size()) {
    return std::uint8_t{0};
  }

  std::array<std::byte, 1> value{};
  const auto read = store_.read(offset, value);

  if (!read) {
    return std::unexpected(read.error());
  }

  return std::to_integer<std::uint8_t>(value.front());
}

std::expected<void, SourceError> CodeStyleStore::flush() {
  return store_.flush();
}

} // namespace portals::detail

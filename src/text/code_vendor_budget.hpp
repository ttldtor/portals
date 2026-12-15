// Private PRTLS-436 pilot helper. Not a public SDK header.
// Budgeted C++23 allowlists for pinned headless Lexilla generated copies.
#pragma once

#include "ILexer.h"
#include "code_allocation_budget.hpp"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <new>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

namespace portals::detail {
// Enabled only around a fresh lexer's single full immutable Lex(0, EOF).
// Restart/Fold callers leave the original editor-history behavior enabled.
inline thread_local bool CODE_VENDOR_SINGLE_PASS = false;

class CodeVendorSinglePassScope {
public:
  CodeVendorSinglePassScope() noexcept
      : previous_(std::exchange(CODE_VENDOR_SINGLE_PASS, true)) {}
  ~CodeVendorSinglePassScope() { CODE_VENDOR_SINGLE_PASS = previous_; }
  CodeVendorSinglePassScope(const CodeVendorSinglePassScope &) = delete;
  CodeVendorSinglePassScope &
  operator=(const CodeVendorSinglePassScope &) = delete;

private:
  bool previous_;
};

inline bool codeVendorSinglePass() noexcept { return CODE_VENDOR_SINGLE_PASS; }

using CodeString =
    std::basic_string<char, std::char_traits<char>, CodeAllocator<char>>;
template <class T> using CodeVector = std::vector<T, CodeAllocator<T>>;
template <class Key, class Value, class Compare = std::less<Key>>
using CodeMap =
    std::map<Key, Value, Compare, CodeAllocator<std::pair<const Key, Value>>>;
template <class Key, class Compare = std::less<Key>>
using CodeSet = std::set<Key, Compare, CodeAllocator<Key>>;

inline std::string_view codeVendorView(const CodeString &text) noexcept {
  return std::string_view(text.data(), text.size());
}

inline bool operator==(const CodeString &left,
                       std::string_view right) noexcept {
  return codeVendorView(left) == right;
}
inline bool operator==(std::string_view left,
                       const CodeString &right) noexcept {
  return left == codeVendorView(right);
}
inline bool operator!=(const CodeString &left,
                       std::string_view right) noexcept {
  return !(left == right);
}
inline bool operator!=(std::string_view left,
                       const CodeString &right) noexcept {
  return !(left == right);
}
inline bool operator<(const CodeString &left, std::string_view right) noexcept {
  return codeVendorView(left) < right;
}
inline bool operator<(std::string_view left, const CodeString &right) noexcept {
  return left < codeVendorView(right);
}
inline bool operator<=(const CodeString &left,
                       std::string_view right) noexcept {
  return codeVendorView(left) <= right;
}
inline bool operator<=(std::string_view left,
                       const CodeString &right) noexcept {
  return left <= codeVendorView(right);
}
inline bool operator>(const CodeString &left, std::string_view right) noexcept {
  return codeVendorView(left) > right;
}
inline bool operator>(std::string_view left, const CodeString &right) noexcept {
  return left > codeVendorView(right);
}
inline bool operator>=(const CodeString &left,
                       std::string_view right) noexcept {
  return codeVendorView(left) >= right;
}
inline bool operator>=(std::string_view left,
                       const CodeString &right) noexcept {
  return left >= codeVendorView(right);
}

/** @brief Integer-to-CodeString conversion with a fixed stack buffer and no
 * transient string. */
template <class T>
  requires std::is_integral_v<T> && !std::is_same_v<std::remove_cv_t<T>, bool>
                                  CodeString codeVendorToString(T value) {
  char buffer[32]{};
  const auto converted = std::to_chars(buffer, buffer + sizeof(buffer), value);
  if (converted.ec != std::errc{}) {
    if (auto budget = currentCodeAllocationBudget()) {
      budget->fail(SourceError::PAGE_TOO_LARGE);
    }
    throw std::bad_alloc{};
  }
  return CodeString(buffer, static_cast<std::size_t>(converted.ptr - buffer));
}

template <class T>
  requires std::is_same_v<std::remove_cv_t<T>, bool>
CodeString codeVendorToString(T value) {
  return value ? CodeString("1") : CodeString("0");
}

inline constexpr std::size_t MAX_VENDOR_ALLOCATION_ALIGNMENT = 64;

/** @brief Hidden prefix storing owning budget and original allocation metadata.
 */
struct alignas(MAX_VENDOR_ALLOCATION_ALIGNMENT) CodeVendorAllocationHeader {
  CodeVendorAllocationHeader(std::shared_ptr<CodeAllocationBudget> budget_,
                             void *base_, std::size_t bytes_,
                             std::size_t alignment_) noexcept
      : budget(std::move(budget_)), base(base_), bytes(bytes_),
        alignment(alignment_) {}
  std::shared_ptr<CodeAllocationBudget> budget;
  void *base{};
  std::size_t bytes{};
  std::size_t alignment{};
};

static_assert(sizeof(CodeVendorAllocationHeader) %
                  MAX_VENDOR_ALLOCATION_ALIGNMENT ==
              0);

/** @brief Allocates payload prefixed by the header from the active TLS lexical
 * budget. Throws bad_alloc with no unbudgeted fallback; rejects over-aligned
 * payloads explicitly.
 */
inline void *codeVendorAllocatePayload(std::size_t payloadBytes,
                                       std::size_t payloadAlignment) {
  if (payloadAlignment == 0 ||
      (payloadAlignment & (payloadAlignment - 1)) != 0 ||
      payloadAlignment > MAX_VENDOR_ALLOCATION_ALIGNMENT) {
    if (auto budget = currentCodeAllocationBudget()) {
      budget->fail(SourceError::PAGE_TOO_LARGE);
    }
    throw std::bad_alloc{};
  }
  auto budget = currentCodeAllocationBudget();
  if (!budget) {
    throw std::bad_alloc{};
  }
  constexpr auto HEADER_BYTES = sizeof(CodeVendorAllocationHeader);
  if (payloadBytes > std::numeric_limits<std::size_t>::max() - HEADER_BYTES) {
    budget->fail(SourceError::PAGE_TOO_LARGE);
    throw std::bad_array_new_length{};
  }
  const auto totalBytes = HEADER_BYTES + payloadBytes;
  auto storage =
      budget->allocate(totalBytes, alignof(CodeVendorAllocationHeader));
  if (!storage) {
    throw std::bad_alloc{};
  }
  auto *base = *storage;
  auto *header = std::construct_at(
      static_cast<CodeVendorAllocationHeader *>(base), std::move(budget), base,
      totalBytes, alignof(CodeVendorAllocationHeader));
  (void)header;
  return static_cast<std::byte *>(base) + HEADER_BYTES;
}

/** @brief Frees payload backing before releasing its budget ownership and
 * charge. */
inline void codeVendorDeallocatePayload(void *payload) noexcept {
  if (!payload) {
    return;
  }
  auto *header = reinterpret_cast<CodeVendorAllocationHeader *>(
      static_cast<std::byte *>(payload) - sizeof(CodeVendorAllocationHeader));
  void *base = header->base;
  const auto bytes = header->bytes;
  const auto alignment = header->alignment;
  auto budget = std::move(header->budget);
  std::destroy_at(header);
  if (budget) {
    budget->deallocate(base, bytes, alignment);
  }
}

template <class T, class... Args> T *codeVendorNewObject(Args &&...args) {
  static_assert(alignof(T) <= MAX_VENDOR_ALLOCATION_ALIGNMENT);
  auto *storage = codeVendorAllocatePayload(sizeof(T), alignof(T));
  try {
    return std::construct_at(static_cast<T *>(storage),
                             std::forward<Args>(args)...);
  } catch (...) {
    codeVendorDeallocatePayload(storage);
    throw;
  }
}

template <class T> void codeVendorDeleteObject(T *object) noexcept {
  if (!object) {
    return;
  }
  std::destroy_at(object);
  codeVendorDeallocatePayload(object);
}

template <class T> void codeVendorDeleteArray(T *pointer) noexcept {
  static_assert(std::is_trivially_destructible_v<T>);
  if (pointer) {
    codeVendorDeallocatePayload(pointer);
  }
}

template <class T> struct CodeArrayDeleter {
  void operator()(T *pointer) const noexcept { codeVendorDeleteArray(pointer); }
};

/** @brief Private-deleter unique_ptr array for released pointer ownership. */
template <class T> using CodeArray = std::unique_ptr<T[], CodeArrayDeleter<T>>;

template <class T> T *codeVendorAllocateArrayStorage(std::size_t count) {
  static_assert(sizeof(T) != 0);
  constexpr auto MAX_SIZE = std::numeric_limits<std::size_t>::max();
  if (count > (MAX_SIZE - sizeof(CodeVendorAllocationHeader)) / sizeof(T)) {
    if (auto budget = currentCodeAllocationBudget()) {
      budget->fail(SourceError::PAGE_TOO_LARGE);
    }
    throw std::bad_array_new_length{};
  }
  return static_cast<T *>(
      codeVendorAllocatePayload(count * sizeof(T), alignof(T)));
}

/** @brief Matches raw new T[count] default-initialization for audited trivial
 * elements. */
template <class T> T *codeVendorNewArray(std::size_t count) {
  static_assert(std::is_trivially_default_constructible_v<T> &&
                std::is_trivially_destructible_v<T>);
  return codeVendorAllocateArrayStorage<T>(count);
}

/** @brief RAII default-initialized array matching raw new T[count] semantics.
 * The payload is left uninitialized for audited trivial elements; a second
 * admitted allocation throwing cannot leak the first guard.
 */
template <class T> CodeArray<T> codeVendorMakeDefaultArray(std::size_t count) {
  return CodeArray<T>(codeVendorNewArray<T>(count));
}

/** @brief Value-initializes elements like std::make_unique<T[]>(count). */
template <class T> T *codeVendorNewArrayValue(std::size_t count) {
  static_assert(std::is_trivially_destructible_v<T>);
  auto *payload = codeVendorAllocateArrayStorage<T>(count);
  try {
    std::uninitialized_value_construct_n(payload, count);
  } catch (...) {
    codeVendorDeallocatePayload(payload);
    throw;
  }
  return payload;
}

template <class T> CodeArray<T> codeVendorMakeArray(std::size_t count) {
  return CodeArray<T>(codeVendorNewArrayValue<T>(count));
}

/** @brief Creates a pinned Lexilla lexer object under the active lexical scope.
 * Throws std::bad_alloc when no active CodeAllocationBudget exists or
 * allocation fails. Returns nullptr for an unknown module languageName. Aliases
 * are resolved by Portals metadata.
 */
Scintilla::ILexer5 *createVendorLexer(std::string_view name);
} // namespace portals::detail

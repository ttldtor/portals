// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0

#pragma once

#include <portals/text_value.hpp>

#include <type_traits>
#include <utility>

namespace {
static_assert(portals::text("literal").resourceKey().empty());
static_assert(portals::i18n("currency").resourceKey() == "currency");
static_assert(std::copy_constructible<portals::TextValue>);
static_assert(std::move_constructible<portals::TextValue>);
static_assert(std::is_copy_assignable_v<portals::TextValue>);
static_assert(std::is_move_assignable_v<portals::TextValue>);
#if defined(_MSVC_STL_VERSION) && defined(_ITERATOR_DEBUG_LEVEL) && _ITERATOR_DEBUG_LEVEL != 0
static_assert(!std::is_nothrow_move_constructible_v<portals::TextValue>);
static_assert(!std::is_nothrow_move_assignable_v<portals::TextValue>);
#else
static_assert(std::is_nothrow_move_constructible_v<portals::TextValue>);
static_assert(std::is_nothrow_move_assignable_v<portals::TextValue>);
#endif
static_assert([] {
  auto original = portals::i18n("key");
  auto copied = original;
  auto transferred = std::move(copied);

  copied = std::move(transferred);

  return copied.resourceKey() == "key";
}());

} // namespace

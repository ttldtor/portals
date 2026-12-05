// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include "../src/widgets/input_mask_state.hpp"

#include <cstdio>
#include <cstdlib>
#include <new>

namespace allocation_test {
thread_local std::ptrdiff_t remaining = -1;
}

void *operator new(std::size_t size) {
  if (allocation_test::remaining == 0) {
    throw std::bad_alloc();
  }

  if (allocation_test::remaining > 0) {
    --allocation_test::remaining;
  }

  if (void *value = std::malloc(size ? size : 1)) {
    return value;
  }

  throw std::bad_alloc();
}

void operator delete(void *value) noexcept {
  std::free(value);
}

void operator delete(void *value, std::size_t) noexcept {
  std::free(value);
}

void *operator new[](std::size_t size) {
  return ::operator new(size);
}

void operator delete[](void *value) noexcept {
  ::operator delete(value);
}

void operator delete[](void *value, std::size_t) noexcept {
  ::operator delete(value);
}

void *operator new(std::size_t size, const std::nothrow_t &) noexcept {
  try {
    return ::operator new(size);
  } catch (...) {
    return nullptr;
  }
}

void *operator new[](std::size_t size, const std::nothrow_t &) noexcept {
  return ::operator new(size, std::nothrow);
}

void operator delete(void *value, const std::nothrow_t &) noexcept {
  ::operator delete(value);
}

void operator delete[](void *value, const std::nothrow_t &) noexcept {
  ::operator delete(value);
}

namespace {
using namespace portals;
constexpr std::ptrdiff_t MAX_ALLOCATION_BUDGET = 256;

// This sweep covers only the mask compiler and candidate-preparation seam, not unrelated widgets.
template <class Work, class Accept> bool sweep(const char *name, Work work, Accept accept) {
  bool observedFailure{};

  for (std::ptrdiff_t budget = 0; budget < MAX_ALLOCATION_BUDGET; ++budget) {
    std::fprintf(stderr, "%s budget=%td\n", name, budget);
    std::fflush(stderr);
    allocation_test::remaining = budget;

    try {
      auto result = work();
      allocation_test::remaining = -1;

      if (result) {
        return observedFailure && accept(*result);
      }

      if (result.error().code != MaskError::NO_MEMORY) {
        std::fprintf(stderr, "%s lost its allocation cause\n", name);
        return false;
      }

      observedFailure = true;
    } catch (...) {
      allocation_test::remaining = -1;
      std::fprintf(stderr, "%s escaped its checked allocation boundary\n", name);
      return false;
    }
  }

  std::fprintf(stderr, "%s did not reach success within the bounded sweep\n", name);
  return false;
}
} // namespace

int main() {
  if (!sweep(
        "compile",
        [] {
          return InputMask::compile("AA-99");
        },
        [](const InputMask &mask) {
          return mask.pattern() == "AA-99";
        })) {
    return 1;
  }

  const auto mask = InputMask::compile("99-99");
  const auto empty = GraphemeText::from("");

  if (!mask || !empty) {
    return 2;
  }

  if (!sweep(
        "prepare",
        [&] {
          return detail::InputMaskAccess::prepare(*mask, *empty, 0, 0, "1234", TextHistoryKind::PASTE, {}, {});
        },
        [](const detail::MaskEdit &edit) {
          return edit.text == "12-34" && edit.cursor == 5;
        })) {
    return 3;
  }

  const auto composedMask = InputMask::compile("A-9");
  const auto prefix = GraphemeText::from("e-");

  if (!composedMask || !prefix) {
    return 4;
  }

  if (!sweep(
        "compose",
        [&] {
          return detail::InputMaskAccess::prepare(*composedMask, *prefix, 2, 2, "\xcc\x81", TextHistoryKind::TYPING, {},
                                                  {});
        },
        [](const detail::MaskEdit &edit) {
          return edit.text == "e\xcc\x81-" && edit.cursor == 4;
        })) {
    return 5;
  }

  return 0;
}

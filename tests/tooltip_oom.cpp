// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include "support/managed_text_fixture.hpp"

namespace {
void bindingAllocationRollback() {
  constexpr std::size_t MAX_BINDING_FAILURE_POINTS = 256;
  std::size_t failures{};

  for (std::size_t point = 0; point < MAX_BINDING_FAILURE_POINTS; ++point) {
    Fixture f;
    auto host = take(f.scene->emplace<OverlayHost>(f.scene->root()));
    auto anchor = take(f.scene->emplace<Label>(host, take(GraphemeText::from("Help"))));
    take(f.scene->overlayHost(host, anchor));

    allocationTest::remaining = static_cast<std::ptrdiff_t>(point);
    auto attached = f.scene->tooltip(anchor, "Owning tooltip allocation boundary");
    allocationTest::remaining = -1;

    if (attached) {
      check(failures > 0, "new binding allocations were exercised");
      std::cout << "tooltip binding allocation failures=" << failures << "; success index=" << point << '\n';
      return;
    }

    ++failures;
    check(treeCause(attached.error(), TreeError::NO_MEMORY), "binding allocation failure keeps typed cause");
    check(take(f.app->tree().inspect(host)).children.size() == 1, "failed binding leaves original host body only");
    check(!f.scene->requiresHoverMotion(), "failed binding publishes no hover requirement");
    take(f.scene->tooltip(anchor, "Retry after rejected allocation"));
  }

  check(false, "binding allocation fixture bound exceeded");
}
} // namespace

int main() {
  try {
    bindingAllocationRollback();
  } catch (const std::exception &failure) {
    allocationTest::remaining = -1;
    std::cerr << failure.what() << '\n';
    return 1;
  }
}

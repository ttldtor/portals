// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/ui.hpp>

int main() {
  auto app = portals::Application::create();
  if (!app) {
    return 1;
  }
  auto scene = portals::ManagedScene::create(**app);
  if (!scene) {
    return 2;
  }
  auto root = portals::ui::mount(**scene, portals::ui::button("Save").tooltip("Write changes"));
  if (!root || !(*scene)->requiresHoverMotion() || (*scene)->requiresPointerMotion()) {
    return 3;
  }
  return (*scene)->close() ? 0 : 4;
}

# Copyright (c) 2026 ttldtor.
# SPDX-License-Identifier: BSL-1.0

add_executable(portals_canvas_gallery main.cpp)
target_link_libraries(portals_canvas_gallery PRIVATE portals::core portals::lyra)
portals_enable_warnings(portals_canvas_gallery)

if(PORTALS_ENABLE_SIXEL)
  target_link_libraries(portals_canvas_gallery PRIVATE portals::sixel)
  target_compile_definitions(portals_canvas_gallery PRIVATE PORTALS_CANVAS_GALLERY_SIXEL=1)
endif()

if(PORTALS_BUILD_TESTS)
  enable_testing()
  add_test(NAME portals.canvas-gallery-help COMMAND portals_canvas_gallery --help)
  set_tests_properties(portals.canvas-gallery-help PROPERTIES PASS_REGULAR_EXPRESSION "Canvas gallery" TIMEOUT 10)
  add_executable(portals_canvas_gallery_test ../../tests/canvas_gallery.cpp)
  target_link_libraries(portals_canvas_gallery_test PRIVATE portals::core)
  if(PORTALS_ENABLE_SIXEL)
    target_link_libraries(portals_canvas_gallery_test PRIVATE portals::sixel)
    target_compile_definitions(portals_canvas_gallery_test PRIVATE PORTALS_CANVAS_GALLERY_SIXEL=1)
  endif()
  portals_enable_warnings(portals_canvas_gallery_test)
  add_test(NAME portals.canvas-gallery-scene COMMAND portals_canvas_gallery_test)
  set_tests_properties(portals.canvas-gallery-scene PROPERTIES TIMEOUT 30)
endif()

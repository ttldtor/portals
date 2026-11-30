# Copyright (c) 2026 ttldtor.
# SPDX-License-Identifier: BSL-1.0

add_executable(portals_mixed_graphics main.cpp)
target_link_libraries(portals_mixed_graphics PRIVATE portals::sixel portals::lyra)
portals_enable_warnings(portals_mixed_graphics)

if(PORTALS_BUILD_TESTS)
  enable_testing()
  add_test(NAME portals.mixed-graphics-help COMMAND portals_mixed_graphics --help)
  set_tests_properties(portals.mixed-graphics-help PROPERTIES
    PASS_REGULAR_EXPRESSION "SIXEL" TIMEOUT 10)
endif()

# Copyright (c) 2026 ttldtor.
# SPDX-License-Identifier: BSL-1.0

add_executable(portals_frame_stream_example main.cpp)
target_link_libraries(portals_frame_stream_example PRIVATE portals::sixel portals::lyra)
portals_enable_warnings(portals_frame_stream_example)

if(PORTALS_BUILD_TESTS)
  enable_testing()
  add_test(NAME portals.frame-stream-help COMMAND portals_frame_stream_example --help)
  set_tests_properties(portals.frame-stream-help PROPERTIES PASS_REGULAR_EXPRESSION "FrameStream" TIMEOUT 10)
  add_executable(portals_frame_stream_example_test ../../tests/frame_stream_example.cpp)
  target_link_libraries(portals_frame_stream_example_test PRIVATE portals::sixel)
  portals_enable_warnings(portals_frame_stream_example_test)
  add_test(NAME portals.frame-stream-native-setup COMMAND portals_frame_stream_example_test)
  set_tests_properties(portals.frame-stream-native-setup PROPERTIES TIMEOUT 30)
endif()

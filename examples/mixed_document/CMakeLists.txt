# Copyright (c) 2026 ttldtor.
# SPDX-License-Identifier: BSL-1.0

add_executable(portals_mixed_document_example main.cpp)
target_link_libraries(portals_mixed_document_example PRIVATE portals::core portals::lyra)
portals_enable_warnings(portals_mixed_document_example)

if(PORTALS_ENABLE_SIXEL)
  target_link_libraries(portals_mixed_document_example PRIVATE portals::sixel)
  target_compile_definitions(portals_mixed_document_example PRIVATE PORTALS_MIXED_DOCUMENT_SIXEL=1)
endif()

if(PORTALS_BUILD_TESTS)
  enable_testing()
  add_test(NAME portals.mixed-document-help COMMAND portals_mixed_document_example --help)
  set_tests_properties(portals.mixed-document-help PROPERTIES
    PASS_REGULAR_EXPRESSION "Mixed document" TIMEOUT 10)
endif()

# Copyright (c) 2026 ttldtor.
# SPDX-License-Identifier: BSL-1.0
cmake_minimum_required(VERSION 3.24)
project(PortalsExternalConsumer LANGUAGES CXX)

find_package(Portals 0.2 CONFIG REQUIRED COMPONENTS sixel)
add_executable(portals_external_consumer main.cpp)
target_link_libraries(portals_external_consumer PRIVATE portals::core portals::sixel)
target_compile_definitions(portals_external_consumer PRIVATE
  EXPECTED_PORTALS_VERSION_MAJOR=${Portals_VERSION_MAJOR}
  EXPECTED_PORTALS_VERSION_MINOR=${Portals_VERSION_MINOR}
  EXPECTED_PORTALS_VERSION_PATCH=${Portals_VERSION_PATCH})
set_target_properties(portals_external_consumer PROPERTIES CXX_EXTENSIONS OFF)

enable_testing()
add_test(NAME consumer.version COMMAND portals_external_consumer)
set_tests_properties(consumer.version PROPERTIES TIMEOUT 15)

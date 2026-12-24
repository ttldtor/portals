cmake_minimum_required(VERSION 3.25)
project(PortalsDrawing LANGUAGES CXX)
option(PORTALS_DRAWING_BUILD_TESTS "Build focused native drawing contract tests" ${PROJECT_IS_TOP_LEVEL})
option(PORTALS_DRAWING_ENABLE "Build native drawing and embedded font resources" ON)
if(NOT PORTALS_DRAWING_ENABLE)
  return()
endif()
if(NOT TARGET portals::core)
  find_package(Portals 0.11 CONFIG REQUIRED)
endif()
# Only reviewed immutable assets enter stb_truetype; documents cannot supply fonts.
function(embed_drawing_font asset expected_hash symbol output)
  set(asset_path "${CMAKE_CURRENT_SOURCE_DIR}/assets/${asset}")
  file(SHA256 "${asset_path}" font_hash)
  if(NOT font_hash STREQUAL expected_hash)
    message(FATAL_ERROR "Embedded ${asset} asset failed its integrity check")
  endif()
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${asset_path}")
  file(READ "${asset_path}" font_bytes HEX)
  string(REGEX REPLACE "(................................)" "\\1\n" font_bytes "${font_bytes}")
  string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," font_bytes "${font_bytes}")
  configure_file("${CMAKE_CURRENT_SOURCE_DIR}/src/builtin_font.inc.in" "${CMAKE_CURRENT_BINARY_DIR}/${output}" @ONLY)
endfunction()
embed_drawing_font(NotoSerif-Regular.ttf
  c8f669ceb2c9c60ccf55198b305e08a997ffca79a38cc7eeb551e643cbe66505 builtinFont builtin_font.inc)
embed_drawing_font(NotoSans-Regular.ttf
  b85c38ecea8a7cfb39c24e395a4007474fa5a4fc864f6ee33309eb4948d232d5 builtinSansFont builtin_sans_font.inc)
embed_drawing_font(NotoSansMono-Regular.ttf
  d9e2b23d19f8230be7146f409a52b1d23117e635e28f2e2892cf91b7382f325b builtinMonoFont builtin_mono_font.inc)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/vendor/stb_truetype.h")
file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/vendor/stb_truetype.h" stb_hash)
if(NOT stb_hash STREQUAL "7a25abf066925a18bbedeeacd636ef3d10b0a925859c1118ce4420fe5e9c5024")
  message(FATAL_ERROR "Vendored stb_truetype differs from the reviewed bounded-allocation patch")
endif()
add_library(portals_drawing STATIC src/drawing.cpp)
add_library(portals::drawing ALIAS portals_drawing)
target_compile_features(portals_drawing PUBLIC cxx_std_23)
set_target_properties(portals_drawing PROPERTIES CXX_EXTENSIONS OFF EXPORT_NAME drawing)
target_link_libraries(portals_drawing PUBLIC portals::core)
target_include_directories(portals_drawing PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<INSTALL_INTERFACE:include>
  PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/vendor" "${CMAKE_CURRENT_BINARY_DIR}")
if(MSVC)
  target_compile_options(portals_drawing PRIVATE /W4 /permissive- /utf-8)
else()
  target_compile_options(portals_drawing PRIVATE -Wall -Wextra -Wpedantic)
endif()
if(PORTALS_DRAWING_BUILD_TESTS)
  enable_testing()
  add_executable(portals_drawing_tests tests/contracts.cpp)
  target_link_libraries(portals_drawing_tests PRIVATE portals::drawing)
  if(MSVC)
    target_compile_options(portals_drawing_tests PRIVATE /utf-8)
  endif()
  add_test(NAME portals.drawing COMMAND portals_drawing_tests)
  add_executable(portals_drawing_allocation_tests tests/allocation_failure.cpp)
  target_compile_features(portals_drawing_allocation_tests PRIVATE cxx_std_23)
  target_include_directories(portals_drawing_allocation_tests PRIVATE include vendor "${CMAKE_CURRENT_BINARY_DIR}")
  target_link_libraries(portals_drawing_allocation_tests PRIVATE portals::core)
  add_test(NAME portals.drawing.allocations COMMAND portals_drawing_allocation_tests)

endif()

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
install(TARGETS portals_drawing EXPORT PortalsDrawingTargets ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(EXPORT PortalsDrawingTargets FILE PortalsDrawingTargets.cmake NAMESPACE portals::
  DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/PortalsDrawing)
configure_package_config_file("${CMAKE_CURRENT_SOURCE_DIR}/PortalsDrawingConfig.cmake.in"
  "${CMAKE_CURRENT_BINARY_DIR}/PortalsDrawingConfig.cmake"
  INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/PortalsDrawing)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/PortalsDrawingConfig.cmake"
  DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/PortalsDrawing)
install(FILES LICENSE.txt vendor/LICENSE.stb assets/OFL.txt vendor/provenance.json
  DESTINATION ${CMAKE_INSTALL_DATADIR}/PortalsDrawing/licenses)

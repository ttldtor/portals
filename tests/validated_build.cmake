# Copyright (c) 2026 ttldtor.
# SPDX-License-Identifier: BSL-1.0
# Internal fixture, called by validated_build_driver.cmake before owned cleanup.
# Compiles/executes/installs real C/C++ archives and examples, then checks sealed
# build failures. Inputs: new root, tooling checkout; errors are fatal, logs retained.
function(testValidatedBuild root tooling)
  set(source "${root}/source é")
  file(MAKE_DIRECTORY "${source}")
  set(build "${root}/build")
  set(helper "${tooling}/tools/package/validated_build.cmake")
  file(WRITE "${source}/CMakeLists.txt" [=[
cmake_minimum_required(VERSION 3.24)
project(ValidatedFixture LANGUAGES C CXX)
set(fixtureObserver "@FIXTURE_OBSERVER@")
execute_process(COMMAND "${CMAKE_COMMAND}" "-DCOUNTER_FILE=${fixtureObserver}"
  -DCOUNTER_KEY=configure -P "${CMAKE_SOURCE_DIR}/count.cmake" COMMAND_ERROR_IS_FATAL ANY)
foreach(option IN ITEMS TESTS EXAMPLES TOOLS DOCS)
  option(PORTALS_BUILD_${option} "Fixture profile" ON)
endforeach()
option(PORTALS_BUILD_FUZZERS "Fixture profile" OFF)
option(PORTALS_ENABLE_SIXEL "Fixture profile" ON)
option(PORTALS_ENABLE_DRAWING "Fixture profile" ON)
add_subdirectory(libs/drawing)
option(PORTALS_ENABLE_GZIP "Fixture profile" OFF)
add_library(portals_utf8proc STATIC utf8.c)
add_library(portals_sixel STATIC sixel.cpp)
add_library(portals_core STATIC core.cpp)
target_compile_features(portals_core PUBLIC cxx_std_23)
target_include_directories(portals_core PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:include>)
target_link_libraries(portals_core PUBLIC portals_utf8proc portals_sixel)
foreach(name IN ITEMS dashboard gallery custom_widget editor_history click_handlers)
  add_executable(portals_${name} main.cpp)
  target_link_libraries(portals_${name} PRIVATE portals_core)
  set_target_properties(portals_${name} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/examples/${name}")
endforeach()
file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/docs/html")
file(WRITE "${CMAKE_BINARY_DIR}/docs/html/index.html" "<html><body>Fixture documentation</body></html>")
file(WRITE "${CMAKE_BINARY_DIR}/docs/html/style.css" "body {}")
file(WRITE "${CMAKE_BINARY_DIR}/docs/html/app.js" "void 0;")
set_target_properties(portals_core PROPERTIES EXPORT_NAME core)
install(TARGETS portals_core portals_sixel portals_utf8proc EXPORT PortalsTargets ARCHIVE DESTINATION lib/Release)
install(EXPORT PortalsTargets NAMESPACE portals:: DESTINATION lib/cmake/Portals)
install(DIRECTORY include/portals DESTINATION include)
install(DIRECTORY drawing-notices/ DESTINATION share/PortalsDrawing/licenses)
install(DIRECTORY hyphenation-notices/ DESTINATION share/Portals/hyphenation)
file(WRITE "${CMAKE_BINARY_DIR}/PortalsConfig.cmake" "include(\"\${CMAKE_CURRENT_LIST_DIR}/PortalsTargets.cmake\")\n")
install(FILES "${CMAKE_BINARY_DIR}/PortalsConfig.cmake" DESTINATION lib/cmake/Portals)
foreach(nativeTarget IN ITEMS portals_core portals_sixel portals_utf8proc portals_dashboard
    portals_gallery portals_custom_widget portals_editor_history portals_click_handlers)
  add_custom_command(TARGET ${nativeTarget} POST_BUILD COMMAND "${CMAKE_COMMAND}"
    "-DCOUNTER_FILE=${fixtureObserver}" "-DCOUNTER_KEY=${nativeTarget}" -P "${CMAKE_SOURCE_DIR}/count.cmake")
endforeach()
add_custom_target(portals_docs)

enable_testing()
add_test(NAME compiled-fixture COMMAND portals_dashboard)
]=])
  # One external observer survives every archived source/build directory.
  set(FIXTURE_OBSERVER "${root}/producer-events.txt")
  file(READ "${source}/CMakeLists.txt" projectText)
  string(CONFIGURE "${projectText}" projectText @ONLY)
  file(WRITE "${source}/CMakeLists.txt" "${projectText}")
  file(MAKE_DIRECTORY "${source}/libs/drawing" "${source}/drawing-notices")
  file(WRITE "${source}/libs/drawing/CMakeLists.txt" [=[
add_library(portals_drawing STATIC drawing.cpp)
set_target_properties(portals_drawing PROPERTIES EXPORT_NAME drawing)
install(TARGETS portals_drawing EXPORT PortalsDrawingTargets ARCHIVE DESTINATION lib/Release)
install(EXPORT PortalsDrawingTargets NAMESPACE portals:: DESTINATION lib/cmake/PortalsDrawing)
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/PortalsDrawingConfig.cmake" "include(\"\${CMAKE_CURRENT_LIST_DIR}/PortalsDrawingTargets.cmake\")\n")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/PortalsDrawingConfig.cmake" DESTINATION lib/cmake/PortalsDrawing)
]=])
  file(WRITE "${source}/libs/drawing/drawing.cpp" "int fixtureDrawing() { return 1; }\n")
  foreach(notice IN ITEMS LICENSE.txt LICENSE.stb OFL.txt provenance.json)
    file(WRITE "${source}/drawing-notices/${notice}" "Fixture notice\n")
  endforeach()
  file(MAKE_DIRECTORY "${source}/include/portals")
  file(WRITE "${source}/include/portals/drawing.hpp" "#pragma once\nint fixtureDrawing();\n")
  file(WRITE "${source}/include/portals/text_hyphenation.hpp" "#pragma once\n")
  file(WRITE "${source}/include/portals/fixture.hpp" "#pragma once\nint core();\n")
  # Match the required payload shape without introducing a product dependency.
  # These are synthetic fixture notices/data, just like drawing-notices above.
  foreach(notice IN ITEMS README.md LPPL-1.3c.txt upstream/hyph-en-us.tex upstream/hyph-ru.tex
      generated/en_us.inc generated/ru.inc generated/manifest.json tools/generate_hyphenation.py)
    get_filename_component(directory "${notice}" DIRECTORY)
    file(MAKE_DIRECTORY "${source}/hyphenation-notices/${directory}")
    file(WRITE "${source}/hyphenation-notices/${notice}" "Synthetic hyphenation packaging fixture data\n")
  endforeach()
  file(WRITE "${source}/utf8.c" "int utf8(void) { return 1; }\n")
  file(WRITE "${source}/sixel.cpp" "int sixel() { return 3; }\n")
  file(WRITE "${source}/core.cpp" "extern \"C\" int utf8(void); int sixel(); int core() { return 38 + utf8() + sixel(); }\n")
  file(WRITE "${source}/count.cmake" [=[
file(LOCK "${COUNTER_FILE}.lock" GUARD PROCESS TIMEOUT 30)
file(APPEND "${COUNTER_FILE}" "${COUNTER_KEY}\n")
]=])
  set(main "#include <portals/fixture.hpp>\nint main() { return core() == 42 ? 0 : 1; }\n")
  file(WRITE "${source}/main.cpp" "${main}")
  # Copy the real packaging implementation into the fixture's committed tooling
  # revision, then exercise bundle.cmake itself against real compiled outputs.
  foreach(input IN ITEMS tools/package/bundle.cmake tools/package/common.cmake
      tools/package/validated_build.cmake tools/package/verify_prepared.cmake
      tools/package/GETTING-STARTED.md tests/bundle_smoke.cmake tools/docs/check_links.py)
    get_filename_component(directory "${input}" DIRECTORY)
    file(MAKE_DIRECTORY "${source}/${directory}")
    file(COPY_FILE "${tooling}/${input}" "${source}/${input}")
  endforeach()
  foreach(input IN ITEMS LICENSE.txt docs/limitations.md vendor/utf8proc/LICENSE.md
      tests/fixtures/unicode/Unicode-LICENSE.txt vendor/textual/LICENSE vendor/lyra/LICENSE.txt
      vendor/monocypher/LICENCE.md examples/replay/data.hpp tools/package/data-README.md
      tools/package/run.ps1 tools/package/run.sh themes/modern.pss themes/turbo.pss
      tests/fixtures/traces/fixture.txt)
    get_filename_component(directory "${input}" DIRECTORY)
    file(MAKE_DIRECTORY "${source}/${directory}")
    file(WRITE "${source}/${input}" "Compiled packaging fixture data\n")
  endforeach()
  file(MAKE_DIRECTORY "${source}/examples/external_consumer")
  file(WRITE "${source}/examples/external_consumer/CMakeLists.txt" [=[
cmake_minimum_required(VERSION 3.24)
project(RelocatedFixture LANGUAGES CXX)
find_package(Portals CONFIG REQUIRED)
find_package(PortalsDrawing CONFIG REQUIRED)
add_executable(consumer main.cpp)
target_link_libraries(consumer PRIVATE portals::core portals::drawing)
enable_testing()
add_test(NAME relocated-real-archive COMMAND consumer)
]=])
  file(WRITE "${source}/examples/external_consumer/main.cpp" "${main}")
  bundleRun("${GIT_EXECUTABLE}" -C "${source}" init -q)
  bundleRun("${GIT_EXECUTABLE}" -C "${source}" add .)
  bundleRun("${GIT_EXECUTABLE}" -C "${source}" -c user.name=Fixture -c user.email=fixture@example.invalid commit -qm fixture)
  execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${source}" rev-parse HEAD
    OUTPUT_VARIABLE commit OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
  set(args -S "${source}" -B "${build}" -G Ninja -DCMAKE_BUILD_TYPE=Release
    -DCMAKE_DISABLE_PRECOMPILE_HEADERS=ON "-DCMAKE_C_COMPILER=${C_COMPILER}" "-DCMAKE_CXX_COMPILER=${CXX_COMPILER}")
  if(CMAKE_HOST_WIN32)
    list(APPEND args -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded "-DCMAKE_CXX_FLAGS=/EHsc /bigobj")
    set(platform windows)
    set(toolchain msvc)
    set(prefix "")
    set(suffix .lib)
    set(exe .exe)
  else()
    set(platform linux)
    set(toolchain gcc14)
    set(prefix lib)
    set(suffix .a)
    set(exe "")
  endif()
  bundleRun("${CMAKE_COMMAND}" ${args})
  bundleRun("${CMAKE_COMMAND}" --build "${build}" --parallel 2)
  find_program(CTEST_EXECUTABLE NAMES ctest REQUIRED)
  bundleRun("${CTEST_EXECUTABLE}" --test-dir "${build}" --output-on-failure --no-tests=error)
  file(STRINGS "${build}/CMakeCache.txt" flags REGEX "^CMAKE_CXX_FLAGS:STRING=" ENCODING UTF-8)
  string(REGEX REPLACE "^[^=]*=" "" flags "${flags}")
  bundleJsonQuote(quotedFlags "${flags}")
  get_filename_component(c "${C_COMPILER}" NAME_WE)
  get_filename_component(cxx "${CXX_COMPILER}" NAME_WE)
  set(receipt "{\"schema_version\":1,\"commit\":\"${commit}\",\"platform\":\"${platform}\",\"configuration\":\"Release\",\"toolchain\":\"${toolchain}\",\"headless\":\"passed\",\"c_compiler\":\"${c}\",\"cxx_compiler\":\"${cxx}\",\"cxx_flags\":${quotedFlags}}\n")
  file(WRITE "${root}/receipt.json" "${receipt}")
  set(proof "${root}/proof.json")
  set(args "-DSOURCE_DIR=${source}" "-DSOURCE_REVISION=${commit}" "-DBUILD_DIR=${build}"
    "-DHEADLESS_RECEIPT=${root}/receipt.json" "-DPROOF_FILE=${proof}")
  # Ordinary PRs intentionally keep their existing compiler (e.g. GNU 13).
  # They must test canonical-profile rejection rather than claim GNU 14 evidence.
  # MSVC and the official GCC 14 release matrix exercise the complete positive path.
  file(GLOB compilerRecords "${build}/CMakeFiles/*/CMakeCCompiler.cmake"
    "${build}/CMakeFiles/*/CMakeCXXCompiler.cmake")
  foreach(record IN LISTS compilerRecords)
    include("${record}")
  endforeach()
  if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux" AND
      (NOT CMAKE_CXX_COMPILER_ID STREQUAL "GNU" OR NOT CMAKE_C_COMPILER_ID STREQUAL "GNU" OR
       NOT CMAKE_CXX_COMPILER_VERSION MATCHES "^14[.]" OR NOT CMAKE_C_COMPILER_VERSION MATCHES "^14[.]"))
    expectValidatedFailure("requires GCC 14" "${CMAKE_COMMAND}" ${args} -DSEAL=ON -P "${helper}")
    if(EXISTS "${proof}")
      message(FATAL_ERROR "Unsupported compiler created canonical build proof")
    endif()
    message(STATUS "Canonical GCC 14 admission correctly rejected ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}; no positive GCC 14 claim")
    return()
  endif()
  bundleRun("${CMAKE_COMMAND}" ${args} -DSEAL=ON -P "${helper}")
  bundleRun("${CMAKE_COMMAND}" ${args} -P "${helper}")
  file(SHA256 "${proof}" originalProofHash)
  expectValidatedFailure("already exists" "${CMAKE_COMMAND}" ${args} -DSEAL=ON -P "${helper}")
  file(SHA256 "${proof}" retainedProofHash)
  if(NOT originalProofHash STREQUAL retainedProofHash)
    message(FATAL_ERROR "Rejected seal overwrote evidence")
  endif()
  set(core "${build}/${prefix}portals_core${suffix}")
  file(COPY_FILE "${core}" "${root}/saved-core")
  file(APPEND "${core}" "mutated")
  expectValidatedFailure("proof differs" "${CMAKE_COMMAND}" ${args} -P "${helper}")
  file(COPY_FILE "${root}/saved-core" "${core}")
  set(drawing "${build}/libs/drawing/${prefix}portals_drawing${suffix}")
  file(COPY_FILE "${drawing}" "${root}/saved-drawing")
  file(APPEND "${drawing}" "mutated")
  expectValidatedFailure("proof differs" "${CMAKE_COMMAND}" ${args} -P "${helper}")
  file(COPY_FILE "${root}/saved-drawing" "${drawing}")
  set(program "${build}/examples/dashboard/portals_dashboard${exe}")
  file(COPY_FILE "${program}" "${root}/saved-example")
  file(REMOVE "${program}")
  expectValidatedFailure("output missing" "${CMAKE_COMMAND}" ${args} -P "${helper}")
  file(COPY_FILE "${root}/saved-example" "${program}")
  file(MAKE_DIRECTORY "${source}/include/portals")
  file(WRITE "${source}/include/portals/untracked.hpp" "// Local uncommitted header\n")
  expectValidatedFailure("Untracked SDK install inputs" "${CMAKE_COMMAND}" ${args} -P "${helper}")
  file(REMOVE "${source}/include/portals/untracked.hpp")
  file(WRITE "${source}/main.cpp" "${main}// tracked mutation\n")
  expectValidatedFailure("tracked changes" "${CMAKE_COMMAND}" ${args} -P "${helper}")
  file(WRITE "${source}/main.cpp" "${main}")
  file(READ "${build}/CMakeCache.txt" cache)
  string(REPLACE "CMAKE_BUILD_TYPE:STRING=Release" "CMAKE_BUILD_TYPE:STRING=Debug" wrongCache "${cache}")
  file(WRITE "${build}/CMakeCache.txt" "${wrongCache}")
  expectValidatedFailure("cache mismatch" "${CMAKE_COMMAND}" ${args} -P "${helper}")
  file(WRITE "${build}/CMakeCache.txt" "${cache}")
  string(REPLACE "passed" "failed" failedReceipt "${receipt}")
  file(WRITE "${root}/receipt.json" "${failedReceipt}")
  expectValidatedFailure("receipt mismatch" "${CMAKE_COMMAND}" ${args} -P "${helper}")
  file(WRITE "${root}/receipt.json" "${receipt}")
  bundleRun("${GIT_EXECUTABLE}" clone -q --local "${source}" "${root}/foreign-source")
  expectValidatedFailure("cache mismatch" "${CMAKE_COMMAND}" ${args}
    "-DSOURCE_DIR=${root}/foreign-source" -P "${helper}")
  bundleRun("${CMAKE_COMMAND}" ${args} -P "${helper}")
  bundleRun("${CMAKE_COMMAND}" --install "${build}" --prefix "${root}/install")
  foreach(name IN ITEMS portals_core portals_sixel portals_utf8proc)
    file(SHA256 "${build}/${prefix}${name}${suffix}" expected)
    file(SHA256 "${root}/install/lib/Release/${prefix}${name}${suffix}" actual)
    if(NOT actual STREQUAL expected)
      message(FATAL_ERROR "Installed fixture library differs from tested build")
    endif()
  endforeach()
  bundleRun("${CMAKE_COMMAND}" ${args} -P "${helper}")
  # Real prepared artifact and relocation recovery: the native archives/examples
  # are compiled once; only the independent installed consumer compiles below.
  if(CMAKE_HOST_WIN32)
    set(fixtureExtension zip)
    set(archive "${root}/prepared.zip")
  else()
    set(fixtureExtension tar.gz)
    set(archive "${root}/prepared.tar.gz")
  endif()
  find_program(fixturePython NAMES python python3 REQUIRED)
  set(bundleWork "${root}/actual-bundle-work")
  bundleRun("${CMAKE_COMMAND}" "-DSOURCE_DIR=${source}" "-DSOURCE_REVISION=${commit}"
    "-DTOOLING_REVISION=${commit}" "-DWORK_DIR=${bundleWork}" "-DOUTPUT_ARCHIVE=${archive}"
    "-DVALIDATED_BUILD_DIR=${build}" "-DBUILD_PROOF=${proof}"
    "-DHEADLESS_RECEIPT=${root}/receipt.json" "-DPYTHON_EXECUTABLE=${fixturePython}"
    "-DC_COMPILER=${C_COMPILER}" "-DCXX_COMPILER=${CXX_COMPILER}"
    -DGENERATOR=Ninja -DPARALLEL=2 -DPREPARE_ONLY=ON
    -P "${source}/tools/package/bundle.cmake")
  expectValidatedFailure("generator/runtime differs" "${CMAKE_COMMAND}"
    "-DSOURCE_DIR=${source}" "-DSOURCE_REVISION=${commit}" "-DWORK_DIR=${root}/wrong-generator"
    "-DOUTPUT_ARCHIVE=${root}/wrong-generator.${fixtureExtension}" "-DVALIDATED_BUILD_DIR=${build}"
    "-DBUILD_PROOF=${proof}" "-DHEADLESS_RECEIPT=${root}/receipt.json"
    "-DGENERATOR=Unix Makefiles" -DPREPARE_ONLY=ON -P "${source}/tools/package/bundle.cmake")
  expectValidatedFailure("compiler argument differs" "${CMAKE_COMMAND}"
    "-DSOURCE_DIR=${source}" "-DSOURCE_REVISION=${commit}" "-DWORK_DIR=${root}/wrong-compiler"
    "-DOUTPUT_ARCHIVE=${root}/wrong-compiler.${fixtureExtension}" "-DVALIDATED_BUILD_DIR=${build}"
    "-DBUILD_PROOF=${proof}" "-DHEADLESS_RECEIPT=${root}/receipt.json"
    "-DCXX_COMPILER=${CMAKE_COMMAND}" -DGENERATOR=Ninja -DPREPARE_ONLY=ON
    -P "${source}/tools/package/bundle.cmake")
  file(SHA256 "${archive}" originalArchiveHash)
  file(COPY_FILE "${bundleWork}/bundle-receipt.txt" "${root}/prepared-receipt.txt")
  set(payload "${bundleWork}/portals-mvp-${platform}-x64-release")
  set(verifier "${tooling}/tools/package/verify_prepared.cmake")
  set(verifyArgs "-DARCHIVE=${archive}" "-DCANDIDATE_RECEIPT=${root}/prepared-receipt.txt"
    "-DSOURCE_REVISION=${commit}" "-DPLATFORM=${platform}" "-DGENERATOR=Ninja")
  expectValidatedFailure("identity/hash/state differs" "${CMAKE_COMMAND}" ${verifyArgs}
    "-DSOURCE_REVISION=0000000000000000000000000000000000000000"
    "-DCXX_COMPILER=${CXX_COMPILER}" "-DWORK_DIR=${root}/wrong-source" -P "${verifier}")
  if(EXISTS "${root}/wrong-source")
    message(FATAL_ERROR "Rejected source created verification work")
  endif()
  file(READ "${root}/prepared-receipt.txt" originalReceipt)
  string(REGEX REPLACE "source_archive_sha256=[^\n]*" "source_archive_sha256=bad" badReceipt "${originalReceipt}")
  file(WRITE "${root}/prepared-receipt.txt" "${badReceipt}")
  expectValidatedFailure("source archive hash is invalid" "${CMAKE_COMMAND}" ${verifyArgs}
    "-DCXX_COMPILER=${CXX_COMPILER}" "-DWORK_DIR=${root}/bad-source-hash" -P "${verifier}")
  string(REGEX REPLACE "source_archive_sha256=[^\n]*" "source_archive_sha256=0000000000000000000000000000000000000000000000000000000000000000" badReceipt "${originalReceipt}")
  file(WRITE "${root}/prepared-receipt.txt" "${badReceipt}")
  expectValidatedFailure("source archive identity differs" "${CMAKE_COMMAND}" ${verifyArgs}
    "-DCXX_COMPILER=${CXX_COMPILER}" "-DWORK_DIR=${root}/mismatched-source-hash" -P "${verifier}")
  file(WRITE "${root}/prepared-receipt.txt" "${originalReceipt}")
  # Simulate a compatible preinstalled package without writing any system path.
  # A consumer that falls through/forces a foreign package must not qualify.
  set(foreignPayload "${root}/foreign-selection")
  file(MAKE_DIRECTORY "${foreignPayload}")
  file(COPY "${payload}/" DESTINATION "${foreignPayload}")
  file(READ "${foreignPayload}/examples/external-consumer/CMakeLists.txt" consumerText)
  string(REPLACE "find_package(Portals CONFIG REQUIRED)"
    "set(Portals_DIR \"${root}/install/lib/cmake/Portals\" CACHE PATH \"\" FORCE)\nfind_package(Portals CONFIG REQUIRED)"
    consumerText "${consumerText}")
  file(WRITE "${foreignPayload}/examples/external-consumer/CMakeLists.txt" "${consumerText}")
  file(READ "${foreignPayload}/manifest.json" foreignManifest)
  bundleWriteHashes("${foreignPayload}" foreignHashes)
  string(JSON foreignManifest SET "${foreignManifest}" files "${foreignHashes}")
  file(WRITE "${foreignPayload}/manifest.json" "${foreignManifest}\n")
  expectValidatedFailure("outside relocated prefix" "${CMAKE_COMMAND}"
    "-DBUNDLE_DIR=${foreignPayload}" "-DTEST_WORK_DIR=${root}/foreign-consumer"
    "-DCXX_COMPILER=${CXX_COMPILER}" -DGENERATOR=Ninja -P "${tooling}/tests/bundle_smoke.cmake")
  expectValidatedFailure("CMAKE_CXX_COMPILER" "${CMAKE_COMMAND}" ${verifyArgs}
    "-DCXX_COMPILER=${root}/missing-compiler" "-DWORK_DIR=${root}/failed-package" -P "${verifier}")
  # This is the official recovery shape: a new package workspace, same immutable
  # prepared archive, no producer configure/build or CTest repetition.
  bundleRun("${CMAKE_COMMAND}" ${verifyArgs} "-DCXX_COMPILER=${CXX_COMPILER}"
    "-DWORK_DIR=${root}/recovered-package" -P "${verifier}")
  expectValidatedFailure("already exists" "${CMAKE_COMMAND}" ${verifyArgs}
    "-DCXX_COMPILER=${CXX_COMPILER}" "-DWORK_DIR=${root}/recovered-package" -P "${verifier}")
  assertProducerEvents("${FIXTURE_OBSERVER}" 1)
  file(COPY_FILE "${FIXTURE_OBSERVER}" "${root}/reuse-events.txt")
  file(SHA256 "${archive}" retainedArchiveHash)
  if(NOT retainedArchiveHash STREQUAL originalArchiveHash)
    message(FATAL_ERROR "Recovery rebuilt producer library or changed its archive")
  endif()
  bundleRun("${CMAKE_COMMAND}" ${args} -P "${helper}")
  file(READ "${root}/recovered-package/preflight/unpacked bundle é/bundle-receipt.txt" recovered)
  if(NOT recovered MATCHES "headless_bundle_smoke=passed")
    message(FATAL_ERROR "Recovery did not create its qualified receipt")
  endif()
  bundleRun("${CMAKE_COMMAND}" -DHELP=ON -P "${helper}")
  # Separate compatibility/control run: the default fresh CLI must still work.
  # Its second real build proves the observer detects other source/build dirs.
  if(CMAKE_HOST_WIN32)
    set(freshArchive "${root}/fresh.zip")
  else()
    set(freshArchive "${root}/fresh.tar.gz")
  endif()
  bundleRun("${CMAKE_COMMAND}" "-DSOURCE_DIR=${source}" "-DSOURCE_REVISION=${commit}"
    "-DTOOLING_REVISION=${commit}" "-DWORK_DIR=${root}/fresh-work" "-DOUTPUT_ARCHIVE=${freshArchive}"
    "-DC_COMPILER=${C_COMPILER}" "-DCXX_COMPILER=${CXX_COMPILER}"
    "-DPYTHON_EXECUTABLE=${fixturePython}" -DGENERATOR=Ninja -DPARALLEL=2
    -P "${source}/tools/package/bundle.cmake")
  assertProducerEvents("${FIXTURE_OBSERVER}" 2)
  bundleRun("${CMAKE_COMMAND}" -DHELP=ON -P "${source}/tools/package/bundle.cmake")
  bundleRun("${CMAKE_COMMAND}" -DHELP=ON -P "${verifier}")
  message(STATUS "Reused SDK compiled once; separate fresh-CLI control detected second build across directories")
  message(STATUS "Real compiled validated-build lifecycle and negative gates passed")
endfunction()

function(expectValidatedFailure pattern)
  execute_process(COMMAND ${ARGN} RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
  if(result EQUAL 0 OR NOT "${output}\n${error}" MATCHES "${pattern}")
    message(FATAL_ERROR "Expected validated-build rejection ${pattern}, got ${result}: ${output}\n${error}")
  endif()
endfunction()

function(assertProducerEvents observer expectedCount)
  file(STRINGS "${observer}" actual)
  set(expected "")
  foreach(index RANGE 1 ${expectedCount})
    list(APPEND expected configure portals_core portals_sixel portals_utf8proc portals_dashboard
      portals_gallery portals_custom_widget portals_editor_history portals_click_handlers)
  endforeach()
  list(SORT actual)
  list(SORT expected)
  if(NOT actual STREQUAL expected)
    message(FATAL_ERROR "Unexpected producer configure/library/example events across build directories: ${actual}")
  endif()
endfunction()

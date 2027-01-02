# Optional developer instrumentation. Ordinary builds do not change flags.
set(PORTALS_SANITIZER "NONE" CACHE STRING "Runtime checks: NONE, ADDRESS (ASan+UBSan), or THREAD (TSan)")
set_property(CACHE PORTALS_SANITIZER PROPERTY STRINGS NONE ADDRESS THREAD)
if(NOT PORTALS_SANITIZER MATCHES "^(NONE|ADDRESS|THREAD)$")
  message(FATAL_ERROR "PORTALS_SANITIZER must be NONE, ADDRESS or THREAD; use separate build directories")
endif()
if(NOT PORTALS_SANITIZER STREQUAL "NONE")
  if(PORTALS_BUILD_FUZZERS)
    message(FATAL_ERROR "PORTALS_BUILD_FUZZERS uses its own instrumentation; select a separate build directory")
  endif()
  if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR
      NOT CMAKE_C_COMPILER_ID MATCHES "^(GNU|Clang)$" OR
      NOT CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang)$")
    message(FATAL_ERROR "PORTALS_SANITIZER requires Linux with GCC or Clang for C and C++")
  endif()
  if(PORTALS_SANITIZER STREQUAL "ADDRESS")
    set(PORTALS_SANITIZER_FLAGS -fsanitize=address,undefined)
  else()
    set(PORTALS_SANITIZER_FLAGS -fsanitize=thread)
  endif()
  add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:${PORTALS_SANITIZER_FLAGS}>
    $<$<COMPILE_LANGUAGE:C,CXX>:-fno-omit-frame-pointer>
    $<$<COMPILE_LANGUAGE:C,CXX>:-fno-optimize-sibling-calls>
    $<$<COMPILE_LANGUAGE:C,CXX>:-O1>
    $<$<COMPILE_LANGUAGE:C,CXX>:-g1>
    $<$<COMPILE_LANGUAGE:C,CXX>:-fno-sanitize-recover=all>)
  add_link_options($<$<LINK_LANGUAGE:C,CXX>:${PORTALS_SANITIZER_FLAGS}>)
endif()

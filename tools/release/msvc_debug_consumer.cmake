# Private diagnostic toolchain: only the named relocated test consumer.
if(CMAKE_PROJECT_NAME STREQUAL "PortalsPackageConsumer")
  set(CMAKE_EXE_LINKER_FLAGS_DEBUG "/DEBUG:FULL /INCREMENTAL:NO" CACHE STRING "Full-symbol nonincremental diagnostic consumer link" FORCE)
  message(STATUS "Applied consumer-only full-symbol nonincremental Debug link policy")
endif()

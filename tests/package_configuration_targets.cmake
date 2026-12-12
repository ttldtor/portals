# Copyright (c) 2026 ttldtor.
# SPDX-License-Identifier: BSL-1.0

# Called by package_install.cmake before installing another producer configuration.
# Reads the configured public component options, returns build targets in output,
# and lets load_cache report an absent/invalid producer cache. No build or I/O mutation.
function(packageConfigurationTargets buildDirectory output)
  load_cache("${buildDirectory}" READ_WITH_PREFIX producer_
    PORTALS_ENABLE_GZIP PORTALS_ENABLE_SIXEL)
  set(targets portals_core)
  foreach(component IN ITEMS GZIP SIXEL)
    if(producer_PORTALS_ENABLE_${component})
      string(TOLOWER "${component}" name)
      list(APPEND targets "portals_${name}")
    endif()
  endforeach()
  set("${output}" "${targets}" PARENT_SCOPE)
endfunction()

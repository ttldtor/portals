add_executable(portals_hue_slider main.cpp)
target_link_libraries(portals_hue_slider PRIVATE portals::core portals::lyra)
portals_enable_warnings(portals_hue_slider)

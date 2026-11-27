# L3: clock. Uptime and local wall time (set by RTC or network later).
if(ESP_PLATFORM)
  idf_component_register(SRCS "src/mc_clock.c"
                         INCLUDE_DIRS "include"
                         REQUIRES mc_base
                         PRIV_REQUIRES esp_timer)
else()
  add_library(mc_clock STATIC src/mc_clock.c)
  target_include_directories(mc_clock PUBLIC include)
  target_link_libraries(mc_clock PUBLIC mc_base)
endif()

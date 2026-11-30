# L3: clock. Uptime and local wall time (set by RTC or network later).
if(ESP_PLATFORM)
  idf_component_register(SRCS "src/mc_clock.c" "clock_texts.c"
                         INCLUDE_DIRS "include"
                         PRIV_INCLUDE_DIRS "."
                         REQUIRES mc_base
                         PRIV_REQUIRES esp_timer mc_lang)
else()
  add_library(mc_clock STATIC src/mc_clock.c clock_texts.c)
  target_include_directories(mc_clock PUBLIC include PRIVATE .)
  target_link_libraries(mc_clock PUBLIC mc_base PRIVATE mc_lang)
endif()

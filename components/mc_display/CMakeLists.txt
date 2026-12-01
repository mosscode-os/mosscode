# L3: display service. Owns the framebuffer, LVGL (init, tick, timer handler,
# UI lock) and decides between partial and full E-paper refresh. The panel
# (driver or simulator) is plugged in at boot.
if(ESP_PLATFORM)
  idf_component_register(SRCS "src/mc_display.c" "src/mc_display_lvgl.c"
                         INCLUDE_DIRS "include"
                         REQUIRES mc_base lvgl
                         PRIV_REQUIRES mc_mem mc_fonts mc_tasks mc_power mc_clock mc_settings esp_timer)
else()
  add_library(mc_display STATIC src/mc_display.c src/mc_display_lvgl.c)
  target_include_directories(mc_display PUBLIC include)
  target_link_libraries(mc_display PUBLIC mc_base lvgl PRIVATE mc_mem mc_fonts mc_tasks mc_power mc_clock mc_settings)
endif()

# L3: display service. Owns the framebuffer and decides between partial and
# full E-paper refresh. The panel (driver or simulator) is plugged in at boot.
if(ESP_PLATFORM)
  idf_component_register(SRCS "src/mc_display.c"
                         INCLUDE_DIRS "include"
                         REQUIRES mc_base
                         PRIV_REQUIRES mc_mem)
else()
  add_library(mc_display STATIC src/mc_display.c)
  target_include_directories(mc_display PUBLIC include)
  target_link_libraries(mc_display PUBLIC mc_base PRIVATE mc_mem)
endif()

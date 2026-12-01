# L3: keyboard layouts. Built-in German and English layouts, keyboard packs
# (read through a source from the package service), the active ones.
if(ESP_PLATFORM)
  idf_component_register(SRCS "src/mc_kbd.c" "src/mc_kbd_layout.c"
                         INCLUDE_DIRS "include"
                         REQUIRES mc_base
                         PRIV_REQUIRES mc_mem mc_settings)
else()
  add_library(mc_kbd STATIC src/mc_kbd.c src/mc_kbd_layout.c)
  target_include_directories(mc_kbd PUBLIC include)
  target_link_libraries(mc_kbd PUBLIC mc_base PRIVATE mc_mem mc_settings)
endif()

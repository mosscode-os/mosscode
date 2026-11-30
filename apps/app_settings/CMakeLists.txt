# L6: built-in app. Talks to the OS only through the gate.
if(ESP_PLATFORM)
  idf_component_register(SRCS "app_settings.c" "settings_texts.c"
                         INCLUDE_DIRS "include"
                         REQUIRES mc_gate)
else()
  add_library(app_settings STATIC app_settings.c settings_texts.c)
  target_include_directories(app_settings PUBLIC include)
  target_link_libraries(app_settings PUBLIC mc_gate)
endif()

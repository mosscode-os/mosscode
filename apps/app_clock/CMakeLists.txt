# L6: built-in app. Talks to the OS only through the gate.
if(ESP_PLATFORM)
  idf_component_register(SRCS "app_clock.c" "clock_app_texts.c"
                         INCLUDE_DIRS "include"
                         REQUIRES mc_gate)
else()
  add_library(app_clock STATIC app_clock.c clock_app_texts.c)
  target_include_directories(app_clock PUBLIC include)
  target_link_libraries(app_clock PUBLIC mc_gate)
endif()

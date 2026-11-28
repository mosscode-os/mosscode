# L6: built-in app. Talks to the OS only through the gate.
if(ESP_PLATFORM)
  idf_component_register(SRCS "app_messages.c"
                         INCLUDE_DIRS "include"
                         REQUIRES mc_gate)
else()
  add_library(app_messages STATIC app_messages.c)
  target_include_directories(app_messages PUBLIC include)
  target_link_libraries(app_messages PUBLIC mc_gate)
endif()

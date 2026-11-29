# L6: built-in app. Talks to the OS only through the gate.
if(ESP_PLATFORM)
  idf_component_register(SRCS "app_meshcore.c"
                         INCLUDE_DIRS "include"
                         REQUIRES mc_gate)
else()
  add_library(app_meshcore STATIC app_meshcore.c)
  target_include_directories(app_meshcore PUBLIC include)
  target_link_libraries(app_meshcore PUBLIC mc_gate)
endif()

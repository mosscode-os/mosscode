# L6: built-in app. Talks to the OS only through the gate.
if(ESP_PLATFORM)
  idf_component_register(SRCS "app_store.c" "store_texts.c"
                         INCLUDE_DIRS "include"
                         REQUIRES mc_gate)
else()
  add_library(app_store STATIC app_store.c store_texts.c)
  target_include_directories(app_store PUBLIC include)
  target_link_libraries(app_store PUBLIC mc_gate)
endif()

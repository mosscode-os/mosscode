# L6: built-in app. Talks to the OS only through the gate.
if(ESP_PLATFORM)
  idf_component_register(SRCS "app_notes.c" "notes_texts.c"
                         INCLUDE_DIRS "include"
                         REQUIRES mc_gate)
else()
  add_library(app_notes STATIC app_notes.c notes_texts.c)
  target_include_directories(app_notes PUBLIC include)
  target_link_libraries(app_notes PUBLIC mc_gate)
endif()

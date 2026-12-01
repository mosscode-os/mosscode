# L6: built-in device test for the bring-up. Talks to the OS only through the gate.
if(ESP_PLATFORM)
  idf_component_register(SRCS "app_diag.c" "diag_texts.c"
                         INCLUDE_DIRS "include"
                         REQUIRES mc_gate)
else()
  add_library(app_diag STATIC app_diag.c diag_texts.c)
  target_include_directories(app_diag PUBLIC include)
  target_link_libraries(app_diag PUBLIC mc_gate)
endif()

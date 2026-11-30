# L6: example built-in app. Talks to the OS only through the gate.
if(ESP_PLATFORM)
  idf_component_register(SRCS "app_hello.c" "hello_texts.c"
                         INCLUDE_DIRS "include"
                         REQUIRES mc_gate)
else()
  add_library(app_hello STATIC app_hello.c hello_texts.c)
  target_include_directories(app_hello PUBLIC include)
  target_link_libraries(app_hello PUBLIC mc_gate)
endif()

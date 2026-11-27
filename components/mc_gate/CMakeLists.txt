# L4: the gate, the only door from apps into the OS.
if(ESP_PLATFORM)
  idf_component_register(SRCS "src/mc_gate.c" "src/mc_caps.c"
                         INCLUDE_DIRS "include"
                         REQUIRES mc_base
                         PRIV_REQUIRES mc_mem)
else()
  add_library(mc_gate STATIC src/mc_gate.c src/mc_caps.c)
  target_include_directories(mc_gate PUBLIC include)
  target_link_libraries(mc_gate PUBLIC mc_base PRIVATE mc_mem)
endif()

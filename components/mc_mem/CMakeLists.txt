# L3: memory owner. Only this component may call heap_caps_*.
if(ESP_PLATFORM)
  idf_component_register(SRCS "src/mc_mem.c" "src/port_esp.c"
                         INCLUDE_DIRS "include"
                         REQUIRES mc_base
                         PRIV_REQUIRES heap)
else()
  add_library(mc_mem STATIC src/mc_mem.c src/port_host.c)
  target_include_directories(mc_mem PUBLIC include)
  target_link_libraries(mc_mem PUBLIC mc_base)
endif()

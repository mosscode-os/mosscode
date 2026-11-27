# L3: task book. Only this component may call xTaskCreate*.
if(ESP_PLATFORM)
  idf_component_register(SRCS "src/mc_tasks.c" "src/port_esp.c"
                         INCLUDE_DIRS "include"
                         REQUIRES mc_base
                         PRIV_REQUIRES freertos)
else()
  add_library(mc_tasks STATIC src/mc_tasks.c src/port_host.c)
  target_include_directories(mc_tasks PUBLIC include)
  target_link_libraries(mc_tasks PUBLIC mc_base)
endif()

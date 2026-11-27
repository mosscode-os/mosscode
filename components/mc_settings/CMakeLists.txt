# L3: settings owner. Only this component may call nvs_open*.
if(ESP_PLATFORM)
  idf_component_register(SRCS "src/mc_settings.c" "src/port_esp.c"
                         INCLUDE_DIRS "include"
                         REQUIRES mc_base
                         PRIV_REQUIRES nvs_flash)
else()
  add_library(mc_settings STATIC src/mc_settings.c src/port_host.c)
  target_include_directories(mc_settings PUBLIC include)
  target_link_libraries(mc_settings PUBLIC mc_base)
endif()

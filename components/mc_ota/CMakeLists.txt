# L3: OS updates over the network into the other app slot (A/B, rollback).
if(ESP_PLATFORM)
  idf_component_register(SRCS "src/mc_ota.c" "src/ota_port_esp.c"
                         INCLUDE_DIRS "include"
                         REQUIRES mc_base
                         PRIV_REQUIRES mc_crypto mc_spore mc_net mc_settings app_update esp_system)
else()
  add_library(mc_ota STATIC src/mc_ota.c src/ota_port_host.c)
  target_include_directories(mc_ota PUBLIC include)
  target_link_libraries(mc_ota PUBLIC mc_base PRIVATE mc_crypto mc_spore mc_net mc_settings)
endif()

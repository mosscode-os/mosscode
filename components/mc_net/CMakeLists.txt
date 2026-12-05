# L3: network. WLAN (one stored network), HTTP(S) downloads, time from NTP.
if(ESP_PLATFORM)
  idf_component_register(SRCS "src/mc_net.c" "src/net_port_esp.c"
                         INCLUDE_DIRS "include"
                         PRIV_INCLUDE_DIRS "src"
                         REQUIRES mc_base
                         PRIV_REQUIRES mc_fs mc_settings mc_tasks mc_clock esp_wifi esp_netif esp_event esp_http_client
                                       esp_timer mbedtls lwip)
else()
  find_package(CURL REQUIRED)
  add_library(mc_net STATIC src/mc_net.c src/net_port_host.c)
  target_include_directories(mc_net PUBLIC include PRIVATE src)
  target_link_libraries(mc_net PUBLIC mc_base PRIVATE mc_fs mc_settings mc_tasks CURL::libcurl)
endif()

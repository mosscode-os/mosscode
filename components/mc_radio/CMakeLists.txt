# L3: radio owner. Settings, airtime, statistics; the backend is the SX1262
# driver on the device and UDP between simulators on the PC.
if(ESP_PLATFORM)
  idf_component_register(SRCS "src/mc_radio.c"
                         INCLUDE_DIRS "include"
                         REQUIRES mc_base
                         PRIV_REQUIRES mc_settings)
else()
  add_library(mc_radio STATIC src/mc_radio.c)
  target_include_directories(mc_radio PUBLIC include)
  target_link_libraries(mc_radio PUBLIC mc_base PRIVATE mc_settings)
endif()

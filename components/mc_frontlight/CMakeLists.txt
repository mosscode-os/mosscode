# L3: frontlight. Keeps on/off and brightness, stores them, drives the backend
# (LED driver on the device, tint in the simulator).
if(ESP_PLATFORM)
  idf_component_register(SRCS "src/mc_frontlight.c"
                         INCLUDE_DIRS "include"
                         REQUIRES mc_base
                         PRIV_REQUIRES mc_settings)
else()
  add_library(mc_frontlight STATIC src/mc_frontlight.c)
  target_include_directories(mc_frontlight PUBLIC include)
  target_link_libraries(mc_frontlight PUBLIC mc_base PRIVATE mc_settings)
endif()

# L3: power. Standby after inactivity (standby screen through a listener,
# sleep through the board backend), battery level.
if(ESP_PLATFORM)
  idf_component_register(SRCS "src/mc_power.c"
                         INCLUDE_DIRS "include"
                         REQUIRES mc_base
                         PRIV_REQUIRES mc_alarm mc_clock mc_frontlight mc_settings mc_tasks)
else()
  add_library(mc_power STATIC src/mc_power.c)
  target_include_directories(mc_power PUBLIC include)
  target_link_libraries(mc_power PUBLIC mc_base PRIVATE mc_alarm mc_clock mc_frontlight mc_settings mc_tasks)
endif()

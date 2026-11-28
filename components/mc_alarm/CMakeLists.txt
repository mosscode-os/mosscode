# L3: alarms and the countdown timer; ring through a backend (buzzer) and a
# listener (shell), wake the device through the power service.
if(ESP_PLATFORM)
  idf_component_register(SRCS "src/mc_alarm.c"
                         INCLUDE_DIRS "include"
                         REQUIRES mc_base
                         PRIV_REQUIRES mc_clock mc_notify mc_settings mc_tasks)
else()
  add_library(mc_alarm STATIC src/mc_alarm.c)
  target_include_directories(mc_alarm PUBLIC include)
  target_link_libraries(mc_alarm PUBLIC mc_base PRIVATE mc_clock mc_notify mc_settings mc_tasks)
endif()

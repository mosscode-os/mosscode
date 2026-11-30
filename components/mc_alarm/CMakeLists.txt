# L3: alarms and the countdown timer; ring through a backend (buzzer) and a
# listener (shell), wake the device through the power service.
if(ESP_PLATFORM)
  idf_component_register(SRCS "src/mc_alarm.c" "alarm_texts.c"
                         INCLUDE_DIRS "include"
                         PRIV_INCLUDE_DIRS "."
                         REQUIRES mc_base
                         PRIV_REQUIRES mc_lang mc_clock mc_notify mc_settings mc_tasks)
else()
  add_library(mc_alarm STATIC src/mc_alarm.c alarm_texts.c)
  target_include_directories(mc_alarm PUBLIC include PRIVATE .)
  target_link_libraries(mc_alarm PUBLIC mc_base PRIVATE mc_lang mc_clock mc_notify mc_settings mc_tasks)
endif()

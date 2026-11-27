# L3: notifications from apps and OS parts for the status bar.
if(ESP_PLATFORM)
  idf_component_register(SRCS "src/mc_notify.c"
                         INCLUDE_DIRS "include"
                         REQUIRES mc_base)
else()
  add_library(mc_notify STATIC src/mc_notify.c)
  target_include_directories(mc_notify PUBLIC include)
  target_link_libraries(mc_notify PUBLIC mc_base)
endif()

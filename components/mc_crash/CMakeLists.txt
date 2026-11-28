# L3: crash book. Counts boots and the crashes of every app; decides the
# safe mode (no background operation after 2 crashes in 3 boots).
if(ESP_PLATFORM)
  idf_component_register(SRCS "src/mc_crash.c"
                         INCLUDE_DIRS "include"
                         REQUIRES mc_base
                         PRIV_REQUIRES mc_settings)
else()
  add_library(mc_crash STATIC src/mc_crash.c)
  target_include_directories(mc_crash PUBLIC include)
  target_link_libraries(mc_crash PUBLIC mc_base PRIVATE mc_settings)
endif()

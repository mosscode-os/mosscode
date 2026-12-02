# L0: NDEF messages (records of NFC tags): reading and building. Pure code,
# apps may use it too (layers.conf, app_libs).
if(ESP_PLATFORM)
  idf_component_register(SRCS "src/mc_ndef.c"
                         INCLUDE_DIRS "include"
                         REQUIRES mc_base)
else()
  add_library(mc_ndef STATIC src/mc_ndef.c)
  target_include_directories(mc_ndef PUBLIC include)
  target_link_libraries(mc_ndef PUBLIC mc_base)
endif()

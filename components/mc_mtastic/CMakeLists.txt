# L3: Meshtastic client node on the radio service (own implementation of the
# on-air protocol: header, protobuf, channel and PKI encryption, flooding).
if(ESP_PLATFORM)
  idf_component_register(SRCS "src/mc_mtastic.c" "src/mt_wire.c" "mtastic_texts.c"
                         INCLUDE_DIRS "include"
                         PRIV_INCLUDE_DIRS "src" "."
                         REQUIRES mc_base
                         PRIV_REQUIRES mc_crypto mc_lang mc_radio mc_clock mc_fs mc_mem mc_notify mc_settings mc_tasks)
else()
  add_library(mc_mtastic STATIC src/mc_mtastic.c src/mt_wire.c mtastic_texts.c)
  target_include_directories(mc_mtastic PUBLIC include PRIVATE src .)
  target_link_libraries(mc_mtastic PUBLIC mc_base PRIVATE mc_crypto mc_lang mc_radio mc_clock mc_fs mc_mem mc_notify mc_settings mc_tasks)
endif()

# L3: NFC owner. Reading and writing tags, card emulation (NTAG215); the
# backend is the ST25R3916 driver on the device and simulated tags on the PC.
if(ESP_PLATFORM)
  idf_component_register(SRCS "src/mc_nfc.c"
                         INCLUDE_DIRS "include"
                         REQUIRES mc_base
                         PRIV_REQUIRES mc_ndef mc_tasks mc_power)
else()
  add_library(mc_nfc STATIC src/mc_nfc.c)
  target_include_directories(mc_nfc PUBLIC include)
  target_link_libraries(mc_nfc PUBLIC mc_base PRIVATE mc_ndef mc_tasks mc_power)
endif()

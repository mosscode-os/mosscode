# L6: built-in NFC app. Talks to the OS only through the gate; NDEF through
# the pure library mc_ndef.
if(ESP_PLATFORM)
  idf_component_register(SRCS "app_nfc.c" "nfc_texts.c"
                         INCLUDE_DIRS "include"
                         REQUIRES mc_gate
                         PRIV_REQUIRES mc_ndef)
else()
  add_library(app_nfc STATIC app_nfc.c nfc_texts.c)
  target_include_directories(app_nfc PUBLIC include)
  target_link_libraries(app_nfc PUBLIC mc_gate PRIVATE mc_ndef)
endif()

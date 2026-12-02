# L2: driver for the ST25R3916 NFC frontend, on M5Unit-NFC (MIT) with
# M5UnitUnified, M5Utility and M5HAL (MIT, submodules in third_party/).
# Device only. The libraries are built into this component, so their
# ESP-IDF component names (M5Utility, ...) do not matter here.
if(ESP_PLATFORM)
  set(TP ${CMAKE_CURRENT_LIST_DIR}/../../third_party)
  file(GLOB_RECURSE M5_NFC ${TP}/m5unit-nfc/src/*.cpp)
  file(GLOB_RECURSE M5_UU ${TP}/m5unitunified/src/*.cpp)
  list(FILTER M5_UU EXCLUDE REGEX "/googletest/")
  file(GLOB_RECURSE M5_UTIL ${TP}/m5utility/src/m5_utility/*.cpp)
  set(M5_SRCS ${M5_NFC} ${M5_UU} ${M5_UTIL} ${TP}/m5hal/src/M5HAL.cpp)
  idf_component_register(SRCS "src/mc_st25r3916.cpp" ${M5_SRCS}
                         INCLUDE_DIRS "include"
                         PRIV_INCLUDE_DIRS ${TP}/m5unit-nfc/src ${TP}/m5unitunified/src ${TP}/m5utility/src
                                           ${TP}/m5hal/src
                         REQUIRES mc_base esp_driver_i2c
                         PRIV_REQUIRES mc_ndef driver esp_adc esp_timer mbedtls)
  # M5Stack's code is not ours: no warnings from it.
  set_source_files_properties(${M5_SRCS} PROPERTIES COMPILE_OPTIONS "-w")
  # The RMT GPIO adapter must not use heap_caps_* (src/m5_no_heap_caps.h).
  set_source_files_properties(${TP}/m5unitunified/src/m5_unit_component/adapter_gpio_v2.cpp PROPERTIES
                              COMPILE_OPTIONS "-w;-include;${CMAKE_CURRENT_LIST_DIR}/src/m5_no_heap_caps.h")
endif()

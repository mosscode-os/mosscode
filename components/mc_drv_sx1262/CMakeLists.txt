# L2: driver for the SX1262 LoRa radio, on RadioLib and its ESP-IDF HAL.
# Device only. Only the SX126x module and what it needs are built.
if(ESP_PLATFORM)
  set(RL ${CMAKE_CURRENT_LIST_DIR}/../../third_party/radiolib/src)
  file(GLOB RL_SX126X ${RL}/modules/SX126x/*.cpp)
  file(GLOB RL_PHY ${RL}/protocols/PhysicalLayer/*.cpp)
  file(GLOB RL_UTILS ${RL}/utils/*.cpp)
  idf_component_register(SRCS "src/mc_sx1262.cpp" ${RL}/Module.cpp ${RL}/Hal.cpp
                              ${RL}/hal/ESP-IDF/EspHal.cpp ${RL_SX126X} ${RL_PHY} ${RL_UTILS}
                         INCLUDE_DIRS "include"
                         PRIV_INCLUDE_DIRS ${RL}
                         REQUIRES mc_base
                         PRIV_REQUIRES esp_driver_gpio esp_driver_spi esp_driver_ledc esp_timer)
  target_compile_definitions(${COMPONENT_LIB} PRIVATE RADIOLIB_STATIC_ONLY=1
                             RADIOLIB_RELAX_RTOS_TICK=1) # delay() busy-waits the rest of a tick
  # RadioLib's own warnings are not ours.
  set_source_files_properties(${RL}/Module.cpp ${RL}/Hal.cpp ${RL}/hal/ESP-IDF/EspHal.cpp
                              ${RL_SX126X} ${RL_PHY} ${RL_UTILS} PROPERTIES COMPILE_OPTIONS "-w")
endif()

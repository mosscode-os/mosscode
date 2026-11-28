# L1: board/HAL of the M5Stack PaperMono: pins, addresses, system I2C bus.
# Device only (no host build).
if(ESP_PLATFORM)
  idf_component_register(SRCS "src/mc_board.c"
                         INCLUDE_DIRS "include"
                         REQUIRES mc_base esp_driver_i2c)
endif()

# L2: driver for the RX8130CE real-time clock (I2C). Device only.
if(ESP_PLATFORM)
  idf_component_register(SRCS "src/mc_rx8130.c"
                         INCLUDE_DIRS "include"
                         REQUIRES mc_base esp_driver_i2c)
endif()

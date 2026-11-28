# L2: driver for the M5IOE1 IO expander (I2C). Device only.
if(ESP_PLATFORM)
  idf_component_register(SRCS "src/mc_ioe.c"
                         INCLUDE_DIRS "include"
                         REQUIRES mc_base esp_driver_i2c)
endif()

# L2: driver for the FT6336G touch controller (I2C). Device only.
if(ESP_PLATFORM)
  idf_component_register(SRCS "src/mc_ft6336.c"
                         INCLUDE_DIRS "include"
                         REQUIRES mc_base esp_driver_i2c)
endif()

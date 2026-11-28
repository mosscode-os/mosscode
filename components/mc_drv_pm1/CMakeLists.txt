# L2: driver for the M5PM1 power management IC (I2C). Device only.
if(ESP_PLATFORM)
  idf_component_register(SRCS "src/mc_pm1.c"
                         INCLUDE_DIRS "include"
                         REQUIRES mc_base esp_driver_i2c)
endif()

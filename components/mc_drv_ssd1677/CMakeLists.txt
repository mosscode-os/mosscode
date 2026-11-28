# L2: driver for the SSD1677 E-paper controller (480 x 800, 4 grays) using
# the waveforms stored in the panel (OTP). Device only.
if(ESP_PLATFORM)
  idf_component_register(SRCS "src/mc_ssd1677.c"
                         INCLUDE_DIRS "include"
                         REQUIRES mc_base esp_driver_spi esp_driver_gpio esp_timer)
endif()

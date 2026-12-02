/*
 * M5Stack PaperMono (C153): ESP32-S3R8, 16 MB flash, 8 MB octal PSRAM.
 * Pins and addresses from docs.m5stack.com/en/core/PaperMono (PinMap,
 * schematic V0.6.2). Not yet checked on hardware.
 */
#pragma once

#include "driver/i2c_master.h"
#include "mc_base.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- ESP32-S3 GPIOs ----------------------------------------------------- */
#define MC_BOARD_I2C_SDA 47 /* system I2C: touch, RTC, PM1, IOE, NFC, IMU, charger */
#define MC_BOARD_I2C_SCL 48
#define MC_BOARD_I2C_HZ  100000

#define MC_BOARD_EPD_MOSI 14 /* SSD1677 on SPI2 */
#define MC_BOARD_EPD_SCK  15
#define MC_BOARD_EPD_CS   16
#define MC_BOARD_EPD_DC   17
#define MC_BOARD_EPD_BUSY 18

#define MC_BOARD_TOUCH_INT 4
#define MC_BOARD_PM1_IRQ   1
#define MC_BOARD_PM1_BOOT  0
#define MC_BOARD_IOE_IRQ   7
#define MC_BOARD_NFC_IRQ   6

#define MC_BOARD_LORA_MOSI 38 /* SX1262 on SPI3 */
#define MC_BOARD_LORA_MISO 40
#define MC_BOARD_LORA_SCK  39
#define MC_BOARD_LORA_NSS  41
#define MC_BOARD_LORA_BUSY 21
#define MC_BOARD_LORA_IRQ  5

#define MC_BOARD_SD_CMD 12 /* microSD, SDMMC 4 bit */
#define MC_BOARD_SD_CLK 13
#define MC_BOARD_SD_D0  11
#define MC_BOARD_SD_D1  10
#define MC_BOARD_SD_D2  9
#define MC_BOARD_SD_D3  8

#define MC_BOARD_KEY_A   2
#define MC_BOARD_KEY_B   3
#define MC_BOARD_BUZZER  42
#define MC_BOARD_PDM_DAT 46
#define MC_BOARD_PDM_CLK 45

/* ---- I2C addresses ------------------------------------------------------ */
#define MC_BOARD_ADDR_TOUCH   0x38 /* FT6336G */
#define MC_BOARD_ADDR_RTC     0x32 /* RX8130CE */
#define MC_BOARD_ADDR_PM1     0x6E /* M5PM1 power management */
#define MC_BOARD_ADDR_IOE     0x4F /* M5IOE1 IO expander */
#define MC_BOARD_ADDR_CHARGER 0x75 /* IP2315, only while M5IOE1 PYG11 connects it */
#define MC_BOARD_ADDR_NFC     0x50 /* ST25R3916 */
#define MC_BOARD_ADDR_IMU     0x68 /* BMI270 */

/* ---- M5IOE1 pins (0-based index = PYGn - 1) ----------------------------- */
#define MC_IOE_TF_DET      0  /* PYG1: microSD inserted (low) */
#define MC_IOE_LORA_ANT_SW 1  /* PYG2 */
#define MC_IOE_EPD_PWR     2  /* PYG3: e-paper 3.3 V */
#define MC_IOE_NFC_EN      3  /* PYG4: NFC (ST25R3916) on, high (M5 PaperMono NFC docs) */
#define MC_IOE_EPD_RST     4  /* PYG5 */
#define MC_IOE_TP_RST      5  /* PYG6 */
#define MC_IOE_LED_G       7  /* PYG8 */
#define MC_IOE_LED_B       8  /* PYG9 */
#define MC_IOE_LORA_RST    9  /* PYG10 */
#define MC_IOE_CHG_I2C     10 /* PYG11: connects the charger to I2C, keep short */
#define MC_IOE_PDM_PWR     11 /* PYG12: microphone power */
#define MC_IOE_TP_PWR      12 /* PYG13: touch power */
#define MC_IOE_TF_PWR      13 /* PYG14: microSD power */

/* ---- M5PM1 GPIOs --------------------------------------------------------- */
#define MC_PM1_RTC_INT    0
#define MC_PM1_LORA_EN    2
#define MC_PM1_FRONTLIGHT 3 /* PWM0 */
#define MC_PM1_IMU_INT    4

/** Starts the system I2C bus (only once; the board owns it). */
mc_err_t mc_board_i2c_init(void);

/** The system I2C bus, NULL before mc_board_i2c_init(). */
i2c_master_bus_handle_t mc_board_i2c_bus(void);

#ifdef __cplusplus
}
#endif

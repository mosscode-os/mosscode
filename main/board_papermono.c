/*
 * PaperMono board glue: wires the L2 drivers to the OS services. Not yet
 * checked on hardware (wave 1).
 */
#include <string.h>

#include "board_papermono.h"
#include "sdkconfig.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_attr.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "driver/spi_master.h"
#include "esp_sleep.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mc_board.h"
#include "mc_clock.h"
#include "mc_catalog_keys.h"
#include "mc_display.h"
#include "mc_fs.h"
#include "mc_ft6336.h"
#include "mc_ioe.h"
#include "mc_log.h"
#include "mc_mem.h"
#include "mc_pm1.h"
#include "mc_rx8130.h"
#include "mc_ssd1677.h"
#include "mc_st25r3916.h"
#include "mc_sx1262.h"
#include "mc_ota.h"
#include "mc_tasks.h"

static const char *TAG = "board";

/* E-paper bring-up variants from menuconfig (main/Kconfig.projbuild). */
#if defined(CONFIG_MC_EPD_WAVE_QUALITY)
#define EPD_WAVE MC_SSD1677_WAVE_QUALITY
#elif defined(CONFIG_MC_EPD_WAVE_TEXT)
#define EPD_WAVE MC_SSD1677_WAVE_TEXT
#else
#define EPD_WAVE MC_SSD1677_WAVE_OTP
#endif
#ifdef CONFIG_MC_EPD_GRAY_MONO_ADDR
#define EPD_GRAY_MONO_ADDR true
#else
#define EPD_GRAY_MONO_ADDR false
#endif
#ifdef CONFIG_MC_EPD_BOOSTER_M5
#define EPD_BOOSTER_M5 true
#else
#define EPD_BOOSTER_M5 false
#endif
#ifdef CONFIG_MC_EPD_GRAY_MASK
#define EPD_GRAY_MASK true
#else
#define EPD_GRAY_MASK false
#endif
#ifdef CONFIG_MC_EPD_PARTIAL_WINDOW
#define EPD_PARTIAL_WINDOW true
#else
#define EPD_PARTIAL_WINDOW false
#endif
#ifdef CONFIG_MC_EPD_SPI_40MHZ
#define EPD_SPI_MHZ 40
#else
#define EPD_SPI_MHZ 20
#endif

#define FRONTLIGHT_PWM_HZ 5000 /* as M5GFX and the Launcher firmware drive it */
#define TOUCH_POLL_MS 25
/* Touch axes against the picture. The FT6336 reports portrait coordinates
 * (active area x 5..475, y 5..795, M5Stack). Should taps land mirrored or
 * turned on the device, set these; the Launcher firmware uses for the
 * PaperMono per rotation (swap, mirror x, mirror y): 0 = 1/0/1, 1 = 0/1/1,
 * 2 = 1/1/0, 3 = 0/0/0, and its portrait mode is rotation 3, untouched. */
#define TOUCH_SWAP_XY  0
#define TOUCH_MIRROR_X 0
#define TOUCH_MIRROR_Y 0

static mc_ioe_t s_ioe;
static mc_pm1_t s_pm1;
static mc_rx8130_t s_rtc;

/* ---- Boot guard ------------------------------------------------------------
 * The drivers have not run on hardware yet. A part that crashes or hangs while
 * it starts must not take the whole device (and the name badge) with it: the
 * part being started is kept in RTC memory, a timer restarts a hung start, and
 * after such a reset the part stays off. RTC memory survives resets but not
 * switching off, so off and on again tries every part once more. */

typedef enum { PART_NONE = 0, PART_SD, PART_TOUCH, PART_LORA, PART_NFC, PART_COUNT } part_t;

static const char *const PART_NAME[PART_COUNT] = {"", "microSD", "touch", "LoRa", "NFC"};
#define GUARD_MAGIC     0x4D435347u /* "MCSG" */
#define GUARD_HANG_US   (15 * 1000 * 1000)

static RTC_NOINIT_ATTR uint32_t s_guard_magic;
static RTC_NOINIT_ATTR uint32_t s_guard_part; /* part being started, PART_NONE between starts */
static RTC_NOINIT_ATTR uint32_t s_guard_off;  /* bit per part that is off */
static esp_timer_handle_t s_guard_timer;

static void guard_hung(void *arg)
{
    (void)arg;
    esp_restart(); /* s_guard_part names the part; it stays off after the restart */
}

static void guard_init(void)
{
    if (esp_reset_reason() == ESP_RST_POWERON || s_guard_magic != GUARD_MAGIC) {
        s_guard_magic = GUARD_MAGIC;
        s_guard_off = 0;
    } else if (s_guard_part > PART_NONE && s_guard_part < PART_COUNT) {
        s_guard_off |= 1u << s_guard_part;
    }
    s_guard_part = PART_NONE;
    for (int p = PART_NONE + 1; p < PART_COUNT; p++) {
        if (s_guard_off & (1u << p)) {
            MC_LOGE(TAG, "%s crashed or hung while starting: off until the device is switched off", PART_NAME[p]);
        }
    }
    const esp_timer_create_args_t args = {.callback = guard_hung, .name = "guard"};
    if (esp_timer_create(&args, &s_guard_timer) != ESP_OK) {
        s_guard_timer = NULL;
    }
}

/* False if the part is off; otherwise watches its start until guard_end(). */
static bool guard_begin(part_t part)
{
    if (s_guard_off & (1u << part)) {
        return false;
    }
    s_guard_part = part;
    if (s_guard_timer) {
        esp_timer_start_once(s_guard_timer, GUARD_HANG_US);
    }
    return true;
}

static void guard_end(void)
{
    if (s_guard_timer) {
        esp_timer_stop(s_guard_timer);
    }
    s_guard_part = PART_NONE;
}

/* Keeps a time set by hand or by the network across power off. */
static mc_err_t rtc_write(const mc_datetime_t *dt)
{
    return mc_rx8130_set(&s_rtc, dt);
}
static mc_ft6336_t s_touch;
static mc_ssd1677_t s_epd;
static mc_mem_quota_t s_quota;
static bool s_has_ioe, s_has_pm1, s_has_touch;

static mc_display_panel_t s_panel;
static mc_frontlight_backend_t s_light;
static mc_power_backend_t s_power;
static mc_alarm_backend_t s_buzzer;
static mc_radio_backend_t s_lora;
static mc_nfc_backend_t s_nfc;
static mc_board_t s_board;

/* ---- E-paper ------------------------------------------------------------- */

static void epd_power(void *ctx, bool on)
{
    (void)ctx;
    mc_ioe_output(&s_ioe, MC_IOE_EPD_PWR, on);
}

static void epd_reset(void *ctx, bool level)
{
    (void)ctx;
    mc_ioe_output(&s_ioe, MC_IOE_EPD_RST, level);
}

static mc_err_t epd_refresh(void *ctx, mc_refresh_t mode, mc_rect_t area, const uint8_t *fb)
{
    (void)ctx;
    return mode == MC_REFRESH_FULL ? mc_ssd1677_full(&s_epd, fb)
                                   : mc_ssd1677_partial(&s_epd, fb, area.x, area.y, area.w, area.h);
}

static bool epd_init(void)
{
    mc_mem_quota_init(&s_quota, "os.board", MC_SSD1677_DMA_BYTES, MC_SSD1677_WORK_BYTES);
    uint8_t *work = mc_mem_alloc(&s_quota, MC_MEM_PSRAM, MC_SSD1677_WORK_BYTES);
    uint8_t *dma = mc_mem_alloc(&s_quota, MC_MEM_INTERNAL, MC_SSD1677_DMA_BYTES);
    if (!work || !dma) {
        MC_LOGE(TAG, "no memory for the E-paper buffers");
        return false;
    }
    mc_ssd1677_config_t cfg = {
        .spi_host = SPI2_HOST,
        .pin_mosi = MC_BOARD_EPD_MOSI,
        .pin_sck = MC_BOARD_EPD_SCK,
        .pin_cs = MC_BOARD_EPD_CS,
        .pin_dc = MC_BOARD_EPD_DC,
        .pin_busy = MC_BOARD_EPD_BUSY,
        .set_power = epd_power,
        .set_reset = epd_reset,
        .work = work,
        .dma = dma,
        .gray_flip_y = true,
        /* bring-up variants, chosen in menuconfig ("Mosscode panel (bring-up)") */
        .partial_window = EPD_PARTIAL_WINDOW,
        .wave = EPD_WAVE,
        .gray_mono_addr = EPD_GRAY_MONO_ADDR,
        .booster_m5 = EPD_BOOSTER_M5,
        .gray_mask = EPD_GRAY_MASK,
        .spi_mhz = EPD_SPI_MHZ,
    };
    return mc_ssd1677_init(&s_epd, &cfg) == MC_OK;
}

/* ---- frontlight ----------------------------------------------------------- */

static void frontlight_apply(void *ctx, int level)
{
    (void)ctx;
    /* Gamma 2 like M5GFX: brightness 0..255 squared, as a 12-bit duty. Even
     * steps of the slider then look even, low levels stay usable. */
    uint32_t v = (uint32_t)(level <= 0 ? 0 : level >= 100 ? 255 : level * 255 / 100);
    uint16_t duty = (uint16_t)((v * v) >> 4);
    if (mc_pm1_pwm(&s_pm1, 0, FRONTLIGHT_PWM_HZ, duty) != MC_OK) {
        MC_LOGW(TAG, "frontlight: PM1 does not answer");
    }
}

/* ---- touch ---------------------------------------------------------------- */

static void touch_task(void *arg)
{
    (void)arg;
    bool was = false;
    for (;;) {
        int x = 0, y = 0;
        bool pressed = false;
        if (mc_ft6336_read(&s_touch, &x, &y, &pressed) == MC_OK && (pressed || was)) {
            if (TOUCH_SWAP_XY) {
                int t = x;
                x = y;
                y = t;
            }
            if (TOUCH_MIRROR_X) {
                x = MC_DISPLAY_W - 1 - x;
            }
            if (TOUCH_MIRROR_Y) {
                y = MC_DISPLAY_H - 1 - y;
            }
            mc_display_pointer(x, y, pressed);
            was = pressed;
        }
        mc_tasks_sleep_ms(TOUCH_POLL_MS);
    }
}

static bool touch_init(void)
{
    mc_ioe_output(&s_ioe, MC_IOE_TP_PWR, true);
    mc_ioe_output(&s_ioe, MC_IOE_TP_RST, false);
    vTaskDelay(pdMS_TO_TICKS(10));
    mc_ioe_output(&s_ioe, MC_IOE_TP_RST, true);
    vTaskDelay(pdMS_TO_TICKS(100));
    return mc_ft6336_init(&s_touch, mc_board_i2c_bus(), MC_BOARD_ADDR_TOUCH) == MC_OK;
}

/* ---- power ----------------------------------------------------------------- */

/* Either key held (both low-active): short press = standby, long = off (mc_power). */
static bool power_key_down(void *ctx)
{
    (void)ctx;
    return gpio_get_level(MC_BOARD_KEY_A) == 0 || gpio_get_level(MC_BOARD_KEY_B) == 0;
}

/* Light sleep: RAM, PSRAM and the E-paper picture stay. Wakes on a touch
 * (FT6336 INT, low) or one of the two keys (low when pressed). */
static bool power_sleep(void *ctx, uint32_t max_ms)
{
    (void)ctx;
    static const int pins[] = {MC_BOARD_TOUCH_INT, MC_BOARD_KEY_A, MC_BOARD_KEY_B};
    /* A finger still on the glass holds the touch INT low and would wake us
     * at once (M5PaperMono-UserDemo waits for it to go high, too). */
    for (int i = 0; i < 40 && gpio_get_level(MC_BOARD_TOUCH_INT) == 0; i++) {
        vTaskDelay(pdMS_TO_TICKS(25));
    }
    for (size_t i = 0; i < sizeof(pins) / sizeof(pins[0]); i++) {
        gpio_wakeup_enable(pins[i], GPIO_INTR_LOW_LEVEL);
    }
    esp_sleep_enable_gpio_wakeup();
    if (max_ms != UINT32_MAX) {
        esp_sleep_enable_timer_wakeup((uint64_t)max_ms * 1000u);
    }
    esp_light_sleep_start();
    esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
    for (size_t i = 0; i < sizeof(pins) / sizeof(pins[0]); i++) {
        gpio_wakeup_disable(pins[i]);
    }
    return cause == ESP_SLEEP_WAKEUP_GPIO;
}

static int power_battery_mv(void *ctx)
{
    (void)ctx;
    uint16_t mv = 0;
    return s_has_pm1 && mc_pm1_battery_mv(&s_pm1, &mv) == MC_OK ? (int)mv : -1;
}

/* The PM1 has no charging flag; on USB with charging enabled it charges
 * (or the cell is full), as the Launcher firmware shows it too. */
/* The charger IP2316 answers on I2C only while the IO expander connects it
 * (PYG11); its register 0xC7 bit 7 means "charging" (M5Unified, measured by
 * M5Stack: 0x82 charging, 0x45 full, 0x00 off). */
#define IP2316_ADDR     0x75
#define IP2316_CHG_STAT 0xC7

static i2c_master_dev_handle_t s_chg_dev;
static mc_mutex_t s_chg_lock;

static void charger_init(void)
{
    i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = IP2316_ADDR, .scl_speed_hz = 100000};
    mc_mutex_init(&s_chg_lock);
    if (i2c_master_bus_add_device(mc_board_i2c_bus(), &cfg, &s_chg_dev) != ESP_OK) {
        s_chg_dev = NULL;
    }
}

static int charger_state(void)
{
    if (!s_chg_dev) {
        return -1;
    }
    i2c_master_bus_handle_t bus = mc_board_i2c_bus();
    int res = -1;
    mc_mutex_lock(&s_chg_lock);
    mc_ioe_output(&s_ioe, MC_IOE_CHG_I2C, true);
    vTaskDelay(pdMS_TO_TICKS(2));
    for (int i = 0; i < 8 && res < 0; i++) {
        uint8_t reg = IP2316_CHG_STAT, v;
        if (i2c_master_probe(bus, IP2316_ADDR, 20) == ESP_OK &&
            i2c_master_transmit_receive(s_chg_dev, &reg, 1, &v, 1, 50) == ESP_OK) {
            res = (v & 0x80) != 0;
        }
    }
    mc_ioe_output(&s_ioe, MC_IOE_CHG_I2C, false);
    mc_mutex_unlock(&s_chg_lock);
    return res;
}

static int power_charging(void *ctx)
{
    (void)ctx;
    bool usb = false;
    if (!s_has_pm1 || mc_pm1_on_usb(&s_pm1, &usb) != MC_OK) {
        return -1;
    }
    if (!usb) {
        return 0;
    }
    int c = s_has_ioe ? charger_state() : -1;
    return c >= 0 ? c : 1; /* charger silent: on USB counts as charging, as before */
}

static void power_off(void *ctx)
{
    (void)ctx;
    if (s_has_pm1 && mc_pm1_power_off(&s_pm1) != MC_OK) {
        MC_LOGW(TAG, "power off: PM1 does not answer");
    }
}

/* ---- LoRa ---------------------------------------------------------------- */

/* Assumed until checked on the device (docs/bringup.md): TCXO 1.6 V on DIO3
 * (the driver falls back to none), DIO2 switches the antenna path. */
static void lora_reset(void *ctx, bool level)
{
    (void)ctx;
    mc_ioe_output(&s_ioe, MC_IOE_LORA_RST, level);
}

static const mc_sx1262_config_t s_lora_cfg = {
    .spi_host = SPI3_HOST,
    .pin_mosi = MC_BOARD_LORA_MOSI,
    .pin_miso = MC_BOARD_LORA_MISO,
    .pin_sck = MC_BOARD_LORA_SCK,
    .pin_nss = MC_BOARD_LORA_NSS,
    .pin_busy = MC_BOARD_LORA_BUSY,
    .pin_dio1 = MC_BOARD_LORA_IRQ,
    .reset = lora_reset,
    /* Stamp LoRa-1262 as in M5Stack's M5PaperMono-UserDemo (main/hal/hal_lora.cpp, MIT):
     * TCXO 3.0 V, LDO regulator, DIO2 as RF switch, 140 mA current limit. */
    .tcxo_volts = 3.0f,
    .dio2_rf_switch = true,
    .regulator_ldo = true,
    .current_limit_ma = 140.0f,
};

static mc_err_t lora_start(void *ctx, const mc_radio_config_t *c)
{
    (void)ctx;
    mc_sx1262_lora_t l = {
        .freq_mhz = (float)c->freq_khz / 1000.0f,
        .bw_khz = (float)c->bw_x10 / 10.0f,
        .sf = c->sf,
        .cr = c->cr,
        .tx_dbm = c->tx_dbm,
        .sync_word = c->sync_word ? c->sync_word : MC_RADIO_SYNC_PRIVATE,
        .preamble = c->preamble,
    };
    if (!guard_begin(PART_LORA)) {
        return MC_ERR_NOT_SUPPORTED;
    }
    mc_err_t err = mc_sx1262_start(&s_lora_cfg, &l);
    guard_end();
    return err;
}

static int lora_recv(void *ctx, uint8_t *buf, int size, float *rssi, float *snr)
{
    (void)ctx;
    return mc_sx1262_recv(buf, size, rssi, snr);
}

static mc_err_t lora_send(void *ctx, const uint8_t *data, int len)
{
    (void)ctx;
    return mc_sx1262_send(data, len);
}

static bool lora_send_done(void *ctx)
{
    (void)ctx;
    return mc_sx1262_send_done();
}

static bool lora_receiving(void *ctx)
{
    (void)ctx;
    return mc_sx1262_receiving();
}

/* Power and antenna switch on; the radio starts with mc_radio_init(). */
static void lora_init(void)
{
    mc_pm1_output(&s_pm1, MC_PM1_LORA_EN, true);
    mc_ioe_output(&s_ioe, MC_IOE_LORA_ANT_SW, true); /* high, as in M5Stack's M5PaperMono-UserDemo */
    mc_ioe_output(&s_ioe, MC_IOE_LORA_RST, true);
    vTaskDelay(pdMS_TO_TICKS(10));
    s_lora = (mc_radio_backend_t){
        .start = lora_start,
        .recv = lora_recv,
        .send = lora_send,
        .send_done = lora_send_done,
        .receiving = lora_receiving,
    };
    s_board.radio = &s_lora;
}

/* ---- NFC (ST25R3916) ------------------------------------------------------ */

static mc_err_t nfc_detect(void *ctx, uint32_t timeout_ms, mc_nfc_tag_t *out)
{
    (void)ctx;
    mc_st25r3916_tag_t t;
    mc_err_t err = mc_st25r3916_detect(timeout_ms, &t);
    if (err != MC_OK) {
        return err;
    }
    *out = (mc_nfc_tag_t){
        .tech = (mc_nfc_tech_t)t.tech,
        .family = (mc_nfc_family_t)t.family,
        .uid_len = t.uid_len,
        .sak = t.sak,
        .atqa = t.atqa,
        .block_size = t.block_size,
        .blocks = t.blocks,
        .user_bytes = t.user_bytes,
    };
    memcpy(out->uid, t.uid, sizeof(out->uid));
    memcpy(out->name, t.name, sizeof(out->name));
    return MC_OK;
}

static mc_err_t nfc_ndef_read(void *ctx, uint8_t *buf, size_t size, size_t *len)
{
    (void)ctx;
    return mc_st25r3916_ndef_read(buf, size, len);
}

static mc_err_t nfc_ndef_write(void *ctx, const uint8_t *msg, size_t len)
{
    (void)ctx;
    return mc_st25r3916_ndef_write(msg, len);
}

static mc_err_t nfc_block_read(void *ctx, uint16_t block, const mc_nfc_key_t *key, uint8_t *out)
{
    (void)ctx;
    return mc_st25r3916_block_read(block, key->bytes, key->key_b, out);
}

static mc_err_t nfc_block_write(void *ctx, uint16_t block, const mc_nfc_key_t *key, const uint8_t *data)
{
    (void)ctx;
    return mc_st25r3916_block_write(block, key->bytes, key->key_b, data);
}

static void nfc_field_off(void *ctx)
{
    (void)ctx;
    mc_st25r3916_field_off();
}

static mc_err_t nfc_emulate_start(void *ctx, const uint8_t uid[7], uint8_t *mem, size_t size)
{
    (void)ctx;
    return mc_st25r3916_emulate_start(uid, mem, size);
}

static int nfc_emulate_run(void *ctx, uint32_t ms)
{
    (void)ctx;
    return mc_st25r3916_emulate_run(ms);
}

static void nfc_emulate_stop(void *ctx)
{
    (void)ctx;
    mc_st25r3916_emulate_stop();
}

/* Chip on through the IO expander, then the driver checks it. */
static void nfc_init(void)
{
    if (!guard_begin(PART_NFC)) {
        return;
    }
    mc_ioe_output(&s_ioe, MC_IOE_NFC_EN, true);
    vTaskDelay(pdMS_TO_TICKS(50)); /* M5PaperMono-UserDemo: 50 ms, then up to 5 tries 20 ms apart */
    mc_st25r3916_config_t cfg = {.bus = mc_board_i2c_bus(), .addr = MC_BOARD_ADDR_NFC, .pin_irq = MC_BOARD_NFC_IRQ};
    bool answers = false;
    for (int i = 0; i < 5 && !answers; i++) {
        if (i > 0) {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
        answers = i2c_master_probe(cfg.bus, MC_BOARD_ADDR_NFC, 50) == ESP_OK;
    }
    mc_err_t err = answers ? mc_st25r3916_init(&cfg) : MC_ERR_NOT_FOUND; /* init only once: it cannot be undone */
    guard_end();
    if (err != MC_OK) {
        MC_LOGE(TAG, "no NFC");
        mc_ioe_output(&s_ioe, MC_IOE_NFC_EN, false);
        return;
    }
    s_nfc = (mc_nfc_backend_t){
        .detect = nfc_detect,
        .ndef_read = nfc_ndef_read,
        .ndef_write = nfc_ndef_write,
        .block_read = nfc_block_read,
        .block_write = nfc_block_write,
        .field_off = nfc_field_off,
        .emulate_start = nfc_emulate_start,
        .emulate_run = nfc_emulate_run,
        .emulate_stop = nfc_emulate_stop,
    };
    s_board.nfc = &s_nfc;
}

/* ---- buzzer ------------------------------------------------------------- */

#define BUZZER_HZ 2700 /* typical resonance of small piezo buzzers */
#define BEEP_US 400000
static esp_timer_handle_t s_beep_timer;
static bool s_beep_on;

static void beep_tick(void *arg)
{
    (void)arg;
    s_beep_on = !s_beep_on;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1, s_beep_on ? 512 : 0); /* 50 % of 10 bit */
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1);
}

static void buzzer_ring(void *ctx, bool on)
{
    (void)ctx;
    if (on) {
        esp_timer_start_periodic(s_beep_timer, BEEP_US);
        return;
    }
    esp_timer_stop(s_beep_timer);
    s_beep_on = true;
    beep_tick(NULL); /* off */
}

static bool buzzer_init(void)
{
    ledc_timer_config_t t = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .timer_num = LEDC_TIMER_1,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .freq_hz = BUZZER_HZ,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ledc_channel_config_t c = {
        .gpio_num = MC_BOARD_BUZZER,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_1,
        .timer_sel = LEDC_TIMER_1,
        .duty = 0,
    };
    esp_timer_create_args_t a = {.callback = beep_tick, .name = "beep"};
    return ledc_timer_config(&t) == ESP_OK && ledc_channel_config(&c) == ESP_OK &&
           esp_timer_create(&a, &s_beep_timer) == ESP_OK;
}

static void keys_init(void)
{
    gpio_config_t io = {
        .pin_bit_mask = (1ULL << MC_BOARD_KEY_A) | (1ULL << MC_BOARD_KEY_B) | (1ULL << MC_BOARD_TOUCH_INT),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&io);
}

/* microSD: power on, mount if a card is in (detect pin low). */
static bool s_sd_in; /* a card is in the slot (debounced), used by the watch task only after the boot */

static bool sd_present(void)
{
    bool level = true;
    return mc_ioe_input(&s_ioe, MC_IOE_TF_DET, true, &level) == MC_OK && !level;
}

static bool sd_mount(void)
{
    mc_ioe_output(&s_ioe, MC_IOE_TF_PWR, true);
    vTaskDelay(pdMS_TO_TICKS(300)); /* as M5Stack's M5PaperMono-UserDemo */
    return mc_fs_mount_sd() == MC_OK;
}

static void sd_init(void)
{
    s_sd_in = sd_present();
    if (!s_sd_in) {
        MC_LOGI(TAG, "no microSD card");
        return;
    }
    sd_mount();
}

/* Watches the detect pin: a card taken out is unmounted and its power
 * switched off, a new one mounted; the OS then scans the card again. Two
 * equal readings a second apart count (the contact bounces on insertion). */
static void sd_task(void *arg)
{
    (void)arg;
    bool last = s_sd_in;
    for (;;) {
        mc_tasks_sleep_ms(1000);
        bool now = sd_present();
        if (now != last) {
            last = now; /* wait for the next reading */
            continue;
        }
        if (now == s_sd_in) {
            continue;
        }
        s_sd_in = now;
        if (now) {
            if (s_guard_off & (1u << PART_SD)) {
                continue; /* crashed at a start: the boot guard keeps it off */
            }
            if (!sd_mount()) {
                mc_ioe_output(&s_ioe, MC_IOE_TF_PWR, false);
                continue; /* unreadable: stays out until it is put in again */
            }
        } else {
            mc_fs_unmount_sd();
            mc_ioe_output(&s_ioe, MC_IOE_TF_PWR, false);
        }
        mc_boot_sd_changed(now);
    }
}

/* ---- board ---------------------------------------------------------------- */

const mc_board_t *mc_board_papermono_init(void)
{
    mc_clock_init();
    if (mc_board_i2c_init() != MC_OK) {
        return NULL;
    }
    i2c_master_bus_handle_t bus = mc_board_i2c_bus();
    /* M5PaperMono-UserDemo waits 500 ms after power-up for the IO expander
     * and the power IC, then tries both up to 3 times, 150 ms apart. */
    int64_t up_ms = esp_timer_get_time() / 1000;
    if (up_ms < 500) {
        vTaskDelay(pdMS_TO_TICKS(500 - up_ms));
    }
    for (int i = 0; i < 3 && !(s_has_ioe && s_has_pm1); i++) {
        if (i > 0) {
            vTaskDelay(pdMS_TO_TICKS(150));
        }
        if (!s_has_pm1) {
            s_has_pm1 = mc_pm1_init(&s_pm1, bus, MC_BOARD_ADDR_PM1) == MC_OK;
        }
        if (!s_has_ioe) {
            s_has_ioe = mc_ioe_init(&s_ioe, bus, MC_BOARD_ADDR_IOE) == MC_OK;
        }
    }
    if (s_has_ioe) {
        /* defined levels: charger off the I2C bus (M5Unified), microphone off (unused) */
        mc_ioe_output(&s_ioe, MC_IOE_CHG_I2C, false);
        mc_ioe_output(&s_ioe, MC_IOE_PDM_PWR, false);
        charger_init();
    }

    /* RTC: local time survives power off */
    if (mc_rx8130_init(&s_rtc, bus, MC_BOARD_ADDR_RTC) == MC_OK) {
        mc_datetime_t now;
        if (mc_rx8130_get(&s_rtc, &now) != MC_OK) {
            MC_LOGW(TAG, "RTC lost its time");
        } else if (mc_clock_restore(&now) != MC_OK) {
            MC_LOGW(TAG, "RTC time not usable: %04d-%02d-%02d", now.year, now.month, now.day);
        }
        mc_clock_set_writer(rtc_write);
    }

    s_board.catalog_keys = mc_catalog_keys;
    s_board.catalog_key_count = MC_CATALOG_KEY_COUNT;

    mc_fs_mount_flash(); /* internal, needs no IO expander */
    guard_init();
    if (s_has_ioe) {
        if (guard_begin(PART_SD)) {
            sd_init();
            guard_end();
        }
        if (guard_begin(PART_TOUCH)) {
            s_has_touch = touch_init();
            guard_end();
        }
        if (epd_init()) {
            s_panel = (mc_display_panel_t){.refresh = epd_refresh, .partial_gray = false};
            s_board.panel = &s_panel;
        }
    } else {
        MC_LOGE(TAG, "IO expander missing: no display, no touch");
    }
    if (s_has_pm1) {
        s_light = (mc_frontlight_backend_t){.apply = frontlight_apply};
        s_board.frontlight = &s_light;
    }
    keys_init();
    s_power = (mc_power_backend_t){
        .sleep = power_sleep,
        .battery_mv = power_battery_mv,
        .charging = power_charging,
        .power_off = power_off,
        .key_down = power_key_down};
    s_board.power = &s_power;
    if (buzzer_init()) {
        s_buzzer = (mc_alarm_backend_t){.ring = buzzer_ring};
        s_board.alarm = &s_buzzer;
    }
    if (s_has_ioe && s_has_pm1) {
        lora_init();
    } else {
        MC_LOGE(TAG, "no LoRa: it needs the IO expander and the power IC");
    }
    if (s_has_ioe) {
        nfc_init();
    }
    return &s_board;
}

static void confirm_task(void *arg)
{
    (void)arg;
    mc_tasks_sleep_ms(60000);
    mc_ota_confirm();
}

void mc_board_papermono_start_confirm(void)
{
    mc_task_params_t p = {.owner = "os", .name = "ota_ok", .fn = confirm_task, .stack_bytes = 3072, .priority = 2};
    mc_tasks_start(&p);
}

void mc_board_papermono_start_sd_watch(void)
{
    if (!s_has_ioe) {
        return;
    }
    mc_task_params_t p = {.owner = "os", .name = "sdcard", .fn = sd_task, .stack_bytes = 8192, .priority = 3};
    mc_tasks_start(&p);
}

void mc_board_papermono_start_touch(void)
{
    if (!s_has_touch) {
        return;
    }
    mc_task_params_t p = {.owner = "os", .name = "touch", .fn = touch_task, .stack_bytes = 4096, .priority = 5};
    mc_tasks_start(&p);
}

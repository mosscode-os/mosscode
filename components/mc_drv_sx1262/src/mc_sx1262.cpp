/*
 * The state handling follows MeshCore's RadioLib wrapper: DIO1 sets a flag;
 * recv reads the packet and restarts receiving, send waits for the flag and
 * goes back to receiving.
 */
#include <new>

#include "RadioLib.h"
#include "hal/ESP-IDF/EspHal.h"

#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mc_log.h"
#include "mc_sx1262.h"

static const char *TAG = "sx1262";

namespace {

enum State { IDLE, RX, TX };

volatile bool g_irq;
State g_state = IDLE;
bool g_started;
uint32_t g_activity_at;      /* ms: since when a preamble or header is seen */
uint32_t g_max_packet_ms = 4000;

alignas(EspHal) uint8_t g_hal_mem[sizeof(EspHal)];
alignas(Module) uint8_t g_mod_mem[sizeof(Module)];
alignas(SX1262) uint8_t g_radio_mem[sizeof(SX1262)];
EspHal *g_hal;
SX1262 *g_radio;

void IRAM_ATTR on_dio1(void)
{
    g_irq = true;
}

uint32_t now_ms()
{
    return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
}

/* Receive and report the preamble too (for receiving()). */
bool start_rx()
{
    int16_t err = g_radio->startReceive(RADIOLIB_SX126X_RX_TIMEOUT_INF,
                                        RADIOLIB_IRQ_RX_DEFAULT_FLAGS | (1UL << RADIOLIB_IRQ_PREAMBLE_DETECTED),
                                        RADIOLIB_IRQ_RX_DEFAULT_MASK, 0);
    if (err != RADIOLIB_ERR_NONE) {
        MC_LOGW(TAG, "startReceive: %d", err);
        g_state = IDLE;
        return false;
    }
    g_state = RX;
    g_activity_at = 0;
    return true;
}

int16_t begin(const mc_sx1262_lora_t *l, float tcxo, bool ldo)
{
    uint8_t sync = l->sync_word ? l->sync_word : RADIOLIB_SX126X_SYNC_WORD_PRIVATE;
    return g_radio->begin(l->freq_mhz, l->bw_khz, l->sf, l->cr, sync, l->tx_dbm, l->preamble, tcxo, ldo);
}

} // namespace

extern "C" mc_err_t mc_sx1262_start(const mc_sx1262_config_t *cfg, const mc_sx1262_lora_t *lora)
{
    if (!g_radio) {
        g_hal = new (g_hal_mem) EspHal(cfg->pin_sck, cfg->pin_miso, cfg->pin_mosi, (spi_host_device_t)cfg->spi_host,
                                       8000000);
        Module *mod = new (g_mod_mem) Module(g_hal, cfg->pin_nss, cfg->pin_dio1, RADIOLIB_NC, cfg->pin_busy);
        g_radio = new (g_radio_mem) SX1262(mod);
    }
    g_started = false;
    if (cfg->reset) {
        cfg->reset(cfg->ctx, false);
        vTaskDelay(pdMS_TO_TICKS(2));
        cfg->reset(cfg->ctx, true);
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    float tcxo = cfg->tcxo_volts;
    int16_t err = begin(lora, tcxo, cfg->regulator_ldo);
    if ((err == RADIOLIB_ERR_SPI_CMD_FAILED || err == RADIOLIB_ERR_SPI_CMD_INVALID) && tcxo > 0.0f) {
        MC_LOGW(TAG, "begin with TCXO %.1f V: %d, trying without", (double)tcxo, err);
        tcxo = 0.0f;
        err = begin(lora, tcxo, cfg->regulator_ldo);
    }
    if (err != RADIOLIB_ERR_NONE) {
        MC_LOGE(TAG, "begin: %d", err);
        return MC_ERR_IO;
    }
    if (cfg->current_limit_ma > 0.0f && g_radio->setCurrentLimit(cfg->current_limit_ma) != RADIOLIB_ERR_NONE) {
        MC_LOGW(TAG, "current limit %.0f mA not set", (double)cfg->current_limit_ma);
    }
    g_radio->setCRC(1);
    if (cfg->dio2_rf_switch) {
        g_radio->setDio2AsRfSwitch(true);
    }
    g_radio->setRxBoostedGainMode(true);
    g_radio->setPacketReceivedAction(on_dio1); /* also the end of a send */
    /* the longest packet with these settings, to drop a stuck header flag */
    g_max_packet_ms = (uint32_t)(g_radio->getTimeOnAir(255) / 1000) + 100;
    g_irq = false;
    if (!start_rx()) {
        return MC_ERR_IO;
    }
    g_started = true;
    MC_LOGI(TAG, "%.3f MHz, BW %.1f kHz, SF%u, CR 4/%u, %d dBm, sync 0x%02x, TCXO %.1f V", (double)lora->freq_mhz,
            (double)lora->bw_khz, lora->sf, lora->cr, lora->tx_dbm, lora->sync_word, (double)tcxo);
    return MC_OK;
}

extern "C" int mc_sx1262_recv(uint8_t *buf, int size, float *rssi, float *snr)
{
    if (!g_started || g_state == TX) {
        return 0;
    }
    int len = 0;
    if (g_irq) {
        g_irq = false;
        len = (int)g_radio->getPacketLength();
        if (len > 0) {
            if (len > size) {
                len = size;
            }
            int16_t err = g_radio->readData(buf, (size_t)len);
            if (err == RADIOLIB_ERR_NONE) {
                *rssi = g_radio->getRSSI();
                *snr = g_radio->getSNR();
            } else {
                MC_LOGW(TAG, "readData: %d", err); /* CRC error and the like */
                len = 0;
            }
        }
        g_state = IDLE;
    }
    if (g_state != RX) {
        start_rx();
    }
    return len;
}

extern "C" mc_err_t mc_sx1262_send(const uint8_t *data, int len)
{
    if (!g_started) {
        return MC_ERR_INVALID_STATE;
    }
    g_irq = false;
    int16_t err = g_radio->startTransmit(const_cast<uint8_t *>(data), (size_t)len);
    if (err != RADIOLIB_ERR_NONE) {
        MC_LOGW(TAG, "startTransmit: %d", err);
        g_radio->standby();
        g_state = IDLE;
        return MC_ERR_IO;
    }
    g_state = TX;
    return MC_OK;
}

extern "C" bool mc_sx1262_send_done(void)
{
    if (g_state != TX || !g_irq) {
        return false;
    }
    g_irq = false;
    g_radio->finishTransmit();
    start_rx();
    return true;
}

extern "C" bool mc_sx1262_receiving(void)
{
    if (!g_started || g_state != RX || g_irq) {
        return false;
    }
    uint32_t irq = g_radio->getIrqFlags();
    const uint32_t seen = RADIOLIB_SX126X_IRQ_PREAMBLE_DETECTED | RADIOLIB_SX126X_IRQ_HEADER_VALID;
    const uint32_t all = seen | RADIOLIB_SX126X_IRQ_HEADER_ERR | RADIOLIB_SX126X_IRQ_SYNC_WORD_VALID;
    if ((irq & RADIOLIB_SX126X_IRQ_HEADER_ERR) || !(irq & seen)) {
        if (irq & RADIOLIB_SX126X_IRQ_HEADER_ERR) {
            g_radio->clearIrqFlags(all);
        }
        g_activity_at = 0;
        return false;
    }
    uint32_t now = now_ms();
    if (!g_activity_at) {
        g_activity_at = now;
    }
    /* a preamble without a header soon after, or a header without the packet: noise */
    uint32_t limit = (irq & RADIOLIB_SX126X_IRQ_HEADER_VALID) ? g_max_packet_ms : 200;
    if (now - g_activity_at > limit) {
        g_radio->clearIrqFlags(all);
        g_activity_at = 0;
        return false;
    }
    return true;
}

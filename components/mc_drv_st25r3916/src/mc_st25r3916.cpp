/*
 * The chip is a reader after mc_st25r3916_init(); emulation switches it to
 * target mode and back. Every reader call switches the field on (by setting
 * the mode), re-activates the tag found by detect, and leaves the field on
 * for field_off(). M5Unit-NFC is not thread-safe: the NFC service calls in
 * here from one thread at a time.
 */
#include <algorithm>
#include <cstring>
#include <new>
#include <string>

#include <M5UnitUnified.hpp>
#include <M5UnitUnifiedNFC.hpp>

#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mc_log.h"
#include "mc_ndef.h"
#include "mc_st25r3916.h"

static const char *TAG = "st25r3916";

using namespace m5::nfc;

namespace {

/* Kept in static storage, constructed once (no heap at boot, no static
 * constructors that run before the OS is up). */
alignas(m5::unit::UnitUnified) uint8_t g_units_mem[sizeof(m5::unit::UnitUnified)];
alignas(m5::unit::UnitNFC) uint8_t g_unit_mem[sizeof(m5::unit::UnitNFC)];
alignas(NFCLayerA) uint8_t g_a_mem[sizeof(NFCLayerA)];
alignas(NFCLayerB) uint8_t g_b_mem[sizeof(NFCLayerB)];
alignas(NFCLayerF) uint8_t g_f_mem[sizeof(NFCLayerF)];
alignas(NFCLayerV) uint8_t g_v_mem[sizeof(NFCLayerV)];
alignas(EmulationLayerA) uint8_t g_emu_mem[sizeof(EmulationLayerA)];

m5::unit::UnitUnified *g_units;
m5::unit::UnitNFC *g_unit;
NFCLayerA *g_a;
NFCLayerB *g_b;
NFCLayerF *g_f;
NFCLayerV *g_v;
EmulationLayerA *g_emu;

/* The tag of the last detect. */
NFC g_tech = NFC::None;
a::PICC g_picc_a;
v::PICC g_picc_v;
bool g_emulating;

enum : uint8_t { TECH_A = 1, TECH_B, TECH_F, TECH_V };
enum : uint8_t { FAM_OTHER, FAM_ULTRALIGHT, FAM_CLASSIC, FAM_ISO_DEP, FAM_VICINITY, FAM_FELICA };

uint32_t now_ms()
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

void copy_name(char out[24], const std::string &s)
{
    size_t n = std::min(s.size(), (size_t)23);
    memcpy(out, s.data(), n);
    out[n] = '\0';
}

bool detect_a(uint32_t ms, mc_st25r3916_tag_t *out)
{
    a::PICC p{};
    if (!g_unit->configureNFCMode(NFC::A) || !g_a->detect(p, ms) || !g_a->identify(p)) {
        return false;
    }
    g_picc_a = p;
    out->tech = TECH_A;
    out->family = p.isMifareClassic()      ? FAM_CLASSIC
                  : p.isMifareUltralight() || p.isNTAG2() ? FAM_ULTRALIGHT
                  : p.isISO14443_4()       ? FAM_ISO_DEP
                                           : FAM_OTHER;
    out->uid_len = std::min<uint8_t>(p.size, 10);
    memcpy(out->uid, p.uid, out->uid_len);
    out->sak = p.sak;
    out->atqa = p.atqa;
    if (out->family == FAM_CLASSIC || out->family == FAM_ULTRALIGHT) {
        out->block_size = p.unitSize();
        out->blocks = p.blocks;
    }
    out->user_bytes = p.userAreaSize();
    copy_name(out->name, p.typeAsString());
    return true;
}

bool detect_v(uint32_t ms, mc_st25r3916_tag_t *out)
{
    v::PICC p{};
    if (!g_unit->configureNFCMode(NFC::V) || !g_v->detect(p, ms)) {
        return false;
    }
    g_picc_v = p;
    out->tech = TECH_V;
    out->family = FAM_VICINITY;
    out->uid_len = 8;
    memcpy(out->uid, p.uid, 8);
    out->block_size = p.block_size;
    out->blocks = p.blocks;
    uint32_t total = (uint32_t)p.blocks * p.block_size;
    uint32_t cc = total > 2040 ? 8 : 4; /* capability container of NDEF type 5 */
    out->user_bytes = (uint16_t)std::min<uint32_t>(total > cc ? total - cc : 0, 0xFFFF);
    copy_name(out->name, p.typeAsString());
    return true;
}

bool detect_b(uint32_t ms, mc_st25r3916_tag_t *out)
{
    b::PICC p{};
    if (!g_unit->configureNFCMode(NFC::B) || !g_b->detect(p, 0x00, ms)) {
        return false;
    }
    out->tech = TECH_B;
    out->family = FAM_ISO_DEP;
    out->uid_len = 4;
    memcpy(out->uid, p.pupi, 4);
    copy_name(out->name, p.typeAsString());
    return true;
}

bool detect_f(uint32_t ms, mc_st25r3916_tag_t *out)
{
    f::PICC p{};
    if (!g_unit->configureNFCMode(NFC::F) || !g_f->detect(p, ms)) {
        return false;
    }
    out->tech = TECH_F;
    out->family = FAM_FELICA;
    out->uid_len = 8;
    memcpy(out->uid, p.idm, 8);
    copy_name(out->name, p.typeAsString());
    return true;
}

/* Field on and the detected tag active again. */
bool reactivate()
{
    if (g_emulating) {
        return false;
    }
    if (g_tech == NFC::A) {
        return g_unit->configureNFCMode(NFC::A) && g_a->reactivate(g_picc_a);
    }
    if (g_tech == NFC::V) {
        return g_unit->configureNFCMode(NFC::V) && g_v->reactivate(g_picc_v);
    }
    return false;
}

} // namespace

extern "C" mc_err_t mc_st25r3916_init(const mc_st25r3916_config_t *cfg)
{
    if (!cfg || !cfg->bus || g_unit) {
        return MC_ERR_INVALID_ARG;
    }
    g_units = new (g_units_mem) m5::unit::UnitUnified();
    g_unit = new (g_unit_mem) m5::unit::UnitNFC(cfg->addr);
    g_a = new (g_a_mem) NFCLayerA(*g_unit);
    g_b = new (g_b_mem) NFCLayerB(*g_unit);
    g_f = new (g_f_mem) NFCLayerF(*g_unit);
    g_v = new (g_v_mem) NFCLayerV(*g_unit);
    g_emu = new (g_emu_mem) EmulationLayerA(*g_unit);

    auto c = g_unit->config();
    c.mode = NFC::A;
    c.using_irq = cfg->pin_irq >= 0;
    c.irq = c.using_irq ? (uint8_t)cfg->pin_irq : 0;
    c.emulation = false;
    g_unit->config(c);
    if (!g_units->add(*g_unit, cfg->bus) || !g_units->begin()) {
        MC_LOGE(TAG, "not found at 0x%02X", cfg->addr);
        g_unit = nullptr;
        return MC_ERR_NOT_FOUND;
    }
    g_unit->disableField();
    MC_LOGI(TAG, "ready (IRQ %d)", cfg->pin_irq);
    return MC_OK;
}

extern "C" mc_err_t mc_st25r3916_detect(uint32_t timeout_ms, mc_st25r3916_tag_t *out)
{
    if (!g_unit || !out) {
        return MC_ERR_INVALID_STATE;
    }
    if (g_emulating) {
        return MC_ERR_INVALID_STATE;
    }
    memset(out, 0, sizeof(*out));
    g_tech = NFC::None;
    uint32_t start = now_ms();
    /* Each round asks every technology briefly; NFC-A first, most tags are A. */
    do {
        if (detect_a(60, out)) {
            g_tech = NFC::A;
            return MC_OK;
        }
        if (detect_v(40, out)) {
            g_tech = NFC::V;
            return MC_OK;
        }
        if (detect_b(30, out)) {
            g_tech = NFC::B;
            return MC_OK;
        }
        if (detect_f(30, out)) {
            g_tech = NFC::F;
            return MC_OK;
        }
        g_unit->disableField();
        vTaskDelay(1); /* let others run between rounds */
    } while (now_ms() - start < timeout_ms);
    return MC_ERR_NOT_FOUND;
}

extern "C" mc_err_t mc_st25r3916_ndef_read(uint8_t *buf, size_t size, size_t *len)
{
    if (!buf || !len) {
        return MC_ERR_INVALID_ARG;
    }
    if (!reactivate()) {
        return g_tech == NFC::A || g_tech == NFC::V ? MC_ERR_IO : MC_ERR_NOT_SUPPORTED;
    }
    ndef::TLV msg;
    bool ok = g_tech == NFC::A ? g_a->ndefRead(msg) : g_v->ndefRead(msg);
    if (!ok) {
        return MC_ERR_IO;
    }
    if (!msg.isMessageTLV()) {
        return MC_ERR_NOT_FOUND;
    }
    /* back to bytes: encode the TLV, then take the message out of it */
    static uint8_t tlv[1100];
    uint32_t need = msg.required();
    if (need > sizeof(tlv)) {
        *len = need > 4 ? need - 4 : need; /* about the message, without the TLV head */
        return MC_ERR_BUF_TOO_SMALL;
    }
    uint32_t n = msg.encode(tlv, sizeof(tlv));
    size_t off = 0, mlen = 0;
    if (n == 0 || mc_ndef_tlv_find(tlv, n, &off, &mlen) != MC_OK) {
        return MC_ERR_IO;
    }
    *len = mlen;
    if (mlen > size) {
        return MC_ERR_BUF_TOO_SMALL;
    }
    memcpy(buf, tlv + off, mlen);
    return MC_OK;
}

extern "C" mc_err_t mc_st25r3916_ndef_write(const uint8_t *msg, size_t len)
{
    static uint8_t tlv[1100];
    size_t n = 0;
    if (mc_ndef_tlv_wrap(msg, len, tlv, sizeof(tlv), &n) != MC_OK) {
        return MC_ERR_INVALID_ARG;
    }
    if (!reactivate()) {
        return g_tech == NFC::A || g_tech == NFC::V ? MC_ERR_IO : MC_ERR_NOT_SUPPORTED;
    }
    ndef::TLV t;
    if (t.decode(tlv, (uint32_t)n) == 0) {
        return MC_ERR_INVALID_ARG;
    }
    bool valid = false;
    if (g_tech == NFC::A) {
        if (!g_picc_a.supportsNDEF()) {
            return MC_ERR_NOT_SUPPORTED;
        }
        /* a blank Ultralight gets its capability container first */
        if (g_a->ndefIsValidFormat(valid) && !valid && g_picc_a.isMifareUltralight() &&
            !g_a->mifareUltralightChangeFormatToNDEF()) {
            return MC_ERR_IO;
        }
        return g_a->ndefWrite(t) ? MC_OK : MC_ERR_IO;
    }
    if (g_v->ndefIsValidFormat(valid) && !valid) {
        return MC_ERR_NOT_SUPPORTED; /* not formatted for NDEF */
    }
    return g_v->ndefWrite(t) ? MC_OK : MC_ERR_IO;
}

extern "C" mc_err_t mc_st25r3916_block_read(uint16_t block, const uint8_t key[6], bool key_b, uint8_t *out)
{
    if (!out || (block > 0xFF && g_tech == NFC::A)) {
        return MC_ERR_INVALID_ARG;
    }
    if (!reactivate()) {
        return g_tech == NFC::A || g_tech == NFC::V ? MC_ERR_IO : MC_ERR_NOT_SUPPORTED;
    }
    if (g_tech == NFC::V) {
        uint8_t rx[32];
        if (!g_v->readBlock(rx, block)) {
            return MC_ERR_IO;
        }
        memcpy(out, rx, g_picc_v.block_size);
        return MC_OK;
    }
    uint8_t b = (uint8_t)block;
    if (g_picc_a.isMifareClassic()) {
        a::mifare::classic::Key k;
        std::copy(key, key + 6, k.begin());
        bool auth = key_b ? g_a->mifareClassicAuthenticateB(b, k) : g_a->mifareClassicAuthenticateA(b, k);
        if (!auth) {
            return MC_ERR_DENIED;
        }
        return g_a->read16(out, b) ? MC_OK : MC_ERR_IO;
    }
    return g_a->read4(out, b) ? MC_OK : MC_ERR_IO;
}

extern "C" mc_err_t mc_st25r3916_block_write(uint16_t block, const uint8_t key[6], bool key_b, const uint8_t *data)
{
    if (!data || (block > 0xFF && g_tech == NFC::A)) {
        return MC_ERR_INVALID_ARG;
    }
    if (!reactivate()) {
        return g_tech == NFC::A || g_tech == NFC::V ? MC_ERR_IO : MC_ERR_NOT_SUPPORTED;
    }
    if (g_tech == NFC::V) {
        return g_v->writeBlock(block, data, g_picc_v.block_size) ? MC_OK : MC_ERR_IO;
    }
    uint8_t b = (uint8_t)block;
    if (g_picc_a.isMifareClassic()) {
        a::mifare::classic::Key k;
        std::copy(key, key + 6, k.begin());
        bool auth = key_b ? g_a->mifareClassicAuthenticateB(b, k) : g_a->mifareClassicAuthenticateA(b, k);
        if (!auth) {
            return MC_ERR_DENIED;
        }
        return g_a->write16(b, data, 16, true) ? MC_OK : MC_ERR_IO;
    }
    return g_a->write4(b, data, 4, true) ? MC_OK : MC_ERR_IO;
}

extern "C" void mc_st25r3916_field_off(void)
{
    if (g_unit && !g_emulating) {
        if (g_tech == NFC::A) {
            g_a->deactivate();
        }
        g_unit->disableField();
    }
}

/* ---- emulation ------------------------------------------------------------ */

extern "C" mc_err_t mc_st25r3916_emulate_start(const uint8_t uid[7], uint8_t *mem, size_t size)
{
    if (!g_unit || !uid || !mem || size > 0xFFFF) {
        return MC_ERR_INVALID_ARG;
    }
    if (g_emulating) {
        mc_st25r3916_emulate_stop();
    }
    g_unit->disableField();
    g_tech = NFC::None;
    auto c = g_unit->config();
    c.emulation = true;
    g_unit->config(c);
    a::PICC p{};
    if (!p.emulate(a::Type::NTAG_215, uid, 7) || !g_unit->configureEmulationMode(NFC::A) ||
        !g_emu->begin(p, mem, (uint32_t)size)) {
        c.emulation = false;
        g_unit->config(c);
        g_unit->configureNFCMode(NFC::A);
        g_unit->disableField();
        MC_LOGW(TAG, "emulation did not start");
        return MC_ERR_IO;
    }
    g_emulating = true;
    return MC_OK;
}

extern "C" int mc_st25r3916_emulate_run(uint32_t ms)
{
    if (!g_emulating) {
        return 0;
    }
    uint32_t start = now_ms();
    do {
        g_unit->update();
        g_emu->update();
        taskYIELD();
    } while (now_ms() - start < ms);
    auto st = g_emu->state();
    return st == EmulationLayerA::State::Ready || st == EmulationLayerA::State::Active ? 2 : 1;
}

extern "C" void mc_st25r3916_emulate_stop(void)
{
    if (!g_emulating) {
        return;
    }
    g_emu->end();
    g_emulating = false;
    auto c = g_unit->config();
    c.emulation = false;
    g_unit->config(c);
    g_unit->configureNFCMode(NFC::A);
    g_unit->disableField();
}

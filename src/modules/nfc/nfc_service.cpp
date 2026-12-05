#include "nfc_service.h"
#include "../spi_bus/spi_bus.h"

#include <Arduino.h>
#include <SPI.h>
#include <M5Unified.h>   // must come before the wiring helper
#include <M5UnitUnified.h>
#include <M5UnitUnifiedNFC.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <wiring/m5_unit_unified_wiring.hpp>

#include <cstdio>
#include <cstring>
#include <new>
#include <string>
#include <vector>

namespace {

namespace classic = m5::nfc::a::mifare::classic;

enum class State : uint8_t { Idle, Ready, Failed };

State g_state = State::Idle;
bool g_field_on = false;

// Created on first use and then kept for good: the library hands `this` to its IRQ handler and
// the unit registry, so tearing them down is not worth the risk. About a few KB of heap.
m5::unit::UnitUnified* g_units = nullptr;
m5::unit::CapCC1101NFC* g_unit = nullptr;
m5::nfc::NFCLayerA* g_nfc_a = nullptr;
m5::nfc::EmulationLayerA* g_emu_a = nullptr;  // created lazily on first nfc_service_emulate_start()
bool g_emulating = false;
std::vector<uint8_t> g_emu_mem;  // backing memory for the emulated tag; EmulationLayerA writes
                                  // straight into this as the reader writes to the tag
m5::nfc::EmulationLayerA::State g_emu_last_logged = m5::nfc::EmulationLayerA::State::None;

// Dedicated polling task (see nfc_service_emulate_start()): a reader's activation cycle can
// complete in single-digit milliseconds, far tighter than the app/menu loop's own cadence can
// guarantee (display, keyboard scanning and Lua dispatch all sit in front of it), so emulation
// is polled from its own task instead, pinned away from that loop entirely.
TaskHandle_t g_emu_task = nullptr;
volatile bool g_emu_task_stop = false;
volatile bool g_emu_task_exited = false;

void nfc_emu_poll_task(void*) {
    while (!g_emu_task_stop) {
        nfc_service_emulate_update();
        vTaskDelay(pdMS_TO_TICKS(1));   // plenty tight for this (native test needed ~9ms), barely any CPU
    }
    g_emu_task_exited = true;
    vTaskDelete(nullptr);   // self-delete: never done to this task from the outside (see stop())
}

// The card that is currently on the cap. It is identified once; later polls only check that the
// same UID is still there and hand this back.
NfcCardInfo g_last = {};
m5::nfc::a::PICC g_picc{};   // the identified PICC, needed to re-activate the card for block access
uint8_t g_last_uid[10] = {};
bool g_have_last = false;

// Block access session. After a scan the card is halted; the first read/write re-activates it and
// it then stays selected until the next scan, a failed operation or nfc_service_stop().
bool g_active = false;

struct AuthState {
    bool valid;
    uint16_t sector;
    bool key_b;
    uint8_t key[6];
};
AuthState g_auth = {};        // last successful MIFARE Classic authentication of the active session
AuthState g_auth_fail = {};   // last failed one, so a sector with a wrong key fails fast

void set_err(const char** err, const char* msg) {
    if (err) *err = msg;
}

bool fail(const char** err, const char* msg) {
    g_state = State::Failed;
    Serial.printf("[NFC] %s\n", msg);
    set_err(err, msg);
    return false;
}

// Caller holds the SpiBusGuard.
bool ensure_init(const char** err) {
    if (g_state == State::Ready) return true;
    if (g_state == State::Failed) {
        set_err(err, "NFC init failed earlier (reboot to retry)");
        return false;
    }
    if (!nfc_service_available()) {
        // Not sticky: the cap can't appear at runtime, but this is a plain "no cap" answer.
        set_err(err, "no CC1101/NFC cap detected");
        return false;
    }

    const uint32_t heap_before = ESP.getFreeHeap();

    g_units = new (std::nothrow) m5::unit::UnitUnified();
    g_unit = new (std::nothrow) m5::unit::CapCC1101NFC();
    if (!g_units || !g_unit) return fail(err, "out of memory for NFC");

    // ST25R3916 over SPI: mode 1, 10 MHz, CS (G6) and IRQ (G4) are fixed inside the library.
    // The shared SPI bus is already running (storage_init), addSPI only begins it if it isn't.
    // The library opens its own transaction with these settings for every register access.
    if (!m5::unit::wiring::addSPI(*g_units, *g_unit, 10000000, 1) || !g_units->begin()) {
        return fail(err, "NFC chip did not respond (check the cap / G3 POWER_EN)");
    }

    g_nfc_a = new (std::nothrow) m5::nfc::NFCLayerA(*g_unit);
    if (!g_nfc_a) return fail(err, "out of memory for NFC");

    g_state = State::Ready;
    g_field_on = true;  // configure_nfc_a() starts the field during begin()
    Serial.printf("[NFC] ready, heap %u -> %u bytes\n", (unsigned)heap_before, (unsigned)ESP.getFreeHeap());
    return true;
}

bool ensure_field_on(const char** err) {
    if (g_field_on) return true;
    if (!g_unit->enableField()) {
        set_err(err, "failed to enable NFC field");
        return false;
    }
    g_field_on = true;
    return true;
}

bool same_uid(const m5::nfc::a::PICC& picc) {
    return g_have_last && picc.size == g_last.uid_len && memcmp(picc.uid, g_last_uid, picc.size) == 0;
}

void fill_info(NfcCardInfo& out, const m5::nfc::a::PICC& picc, bool identified) {
    memset(&out, 0, sizeof(out));
    snprintf(out.tech, sizeof(out.tech), "A");
    snprintf(out.type, sizeof(out.type), "%s", picc.typeAsString().c_str());

    uint8_t n = picc.size;
    if (n > sizeof(picc.uid)) n = sizeof(picc.uid);
    out.uid_len = n;
    size_t pos = 0;
    for (uint8_t i = 0; i < n && pos + 3 < sizeof(out.uid); i++) {
        pos += snprintf(out.uid + pos, sizeof(out.uid) - pos, i ? ":%02X" : "%02X", picc.uid[i]);
    }

    out.atqa = picc.atqa;
    out.sak = picc.sak;
    out.user_size = picc.userAreaSize();
    out.total_size = picc.totalSize();
    out.iso14443_4 = picc.isISO14443_4();
    out.identified = identified;

    // Block access: MIFARE Classic (16-byte blocks, keyed) and Ultralight/NTAG (4-byte pages).
    // Blocks above 255 (none of these cards have them) can't be addressed by the library calls.
    const bool is_classic = picc.isMifareClassic();
    const bool is_pages = m5::nfc::a::supports_NFC(picc.type);
    out.readable = picc.valid() && picc.blocks > 0 && picc.blocks <= 256 && (is_classic || is_pages);
    if (out.readable) {
        out.needs_key = is_classic;
        out.unit = is_classic ? 16 : 4;
        out.blocks = picc.blocks;
        out.first_user = picc.firstUserBlock();
        out.last_user = picc.lastUserBlock();
    }
}

// The emulation layer in the M5Unit-NFC library only emulates NTAG 2xx and the base "MIFARE
// Ultralight" type (see EmulationLayerA::begin() in the library: it checks picc.isNTAG2() ||
// picc.type == Type::MIFARE_Ultralight and refuses everything else, MIFARE Classic included -
// crypto1 authentication is not implemented on the emulation side). These names match exactly
// what fill_info() above puts in NfcCardInfo.type for those types, via picc.typeAsString().
m5::nfc::a::Type emulate_type_from_name(const char* name) {
    using Type = m5::nfc::a::Type;
    struct Entry { const char* name; Type type; };
    static const Entry table[] = {
        {"MIFARE Ultralight", Type::MIFARE_Ultralight},
        {"NTAG 203", Type::NTAG_203},
        {"NTAG 210u", Type::NTAG_210u},
        {"NTAG 210", Type::NTAG_210},
        {"NTAG 212", Type::NTAG_212},
        {"NTAG 213", Type::NTAG_213},
        {"NTAG 215", Type::NTAG_215},
        {"NTAG 216", Type::NTAG_216},
    };
    if (name) {
        for (auto& e : table) {
            if (strcmp(name, e.name) == 0) return e.type;
        }
    }
    return Type::Unknown;
}

bool auth_matches(const AuthState& a, uint16_t sector, bool key_b, const uint8_t* key) {
    return a.valid && a.sector == sector && a.key_b == key_b && memcmp(a.key, key, 6) == 0;
}

void auth_remember(AuthState& a, uint16_t sector, bool key_b, const uint8_t* key) {
    a.valid = true;
    a.sector = sector;
    a.key_b = key_b;
    memcpy(a.key, key, 6);
}

// Common start of a block operation. Caller holds the SpiBusGuard.
bool prepare_block_io(uint16_t block, const char** err) {
    if (!ensure_init(err)) return false;
    if (!g_have_last) {
        set_err(err, "no card: call nfc.scan() first");
        return false;
    }
    if (!g_last.readable) {
        set_err(err, "this card type has no block memory");
        return false;
    }
    if (block >= g_last.blocks || block > 255) {
        set_err(err, "block out of range for this card");
        return false;
    }

    g_units->update();
    if (!ensure_field_on(err)) return false;

    if (!g_active) {
        g_auth.valid = false;
        // Wakes the (halted) card and selects it as the identified PICC, so the layer knows its
        // real type instead of the SAK-based guess that select() alone would give.
        if (!g_nfc_a->reactivate(g_picc)) {
            set_err(err, "card not found: keep it on the reader");
            return false;
        }
        g_active = true;
    }
    return true;
}

// MIFARE Classic: authenticate the sector of `block` (unless this session already did with the
// same key). A failed authentication drops the card out of the active state.
bool classic_auth(uint16_t block, const NfcAccess& acc, const char** err) {
    const uint16_t sector = classic::get_sector(block);
    classic::Key key = classic::DEFAULT_KEY;
    if (acc.has_key) memcpy(key.data(), acc.key, 6);

    if (auth_matches(g_auth, sector, acc.key_b, key.data())) return true;
    if (auth_matches(g_auth_fail, sector, acc.key_b, key.data())) {
        set_err(err, "authentication failed (wrong key?)");   // don't hammer the card again
        return false;
    }

    const uint16_t trailer = classic::get_sector_trailer_block(block);
    const bool ok = acc.key_b ? g_nfc_a->mifareClassicAuthenticateB(trailer, key)
                              : g_nfc_a->mifareClassicAuthenticateA(trailer, key);
    if (!ok) {
        auth_remember(g_auth_fail, sector, acc.key_b, key.data());
        g_auth.valid = false;
        g_active = false;   // a failed authentication leaves the card unselected
        set_err(err, "authentication failed (wrong key?)");
        return false;
    }
    auth_remember(g_auth, sector, acc.key_b, key.data());
    return true;
}

}  // namespace

bool nfc_service_available() {
    return spi_bus_cap_type() == SPI_CAP_CC1101;
}

NfcScanStatus nfc_service_scan(NfcCardInfo& out, uint32_t timeout_ms, const char** err) {
    set_err(err, nullptr);

    SpiBusGuard bus;
    if (!ensure_init(err)) return NFC_SCAN_ERROR;

    g_units->update();
    if (!ensure_field_on(err)) return NFC_SCAN_ERROR;

    // A scan starts from scratch: the polling below wakes and halts the card, which ends any
    // block-access session, and a key that failed earlier gets another chance.
    g_active = false;
    g_auth.valid = false;
    g_auth_fail.valid = false;

    // Poll with WUPA, not REQA (what the library's detect() uses). Reading a card halts it, and a
    // halted card ignores REQA, so a card resting on the cap would vanish after its first read.
    // WUPA answers both idle and halted cards. It polls for the whole timeout when nothing is there.
    m5::nfc::a::PICC picc{};
    bool seen = false;
    const uint32_t start = millis();
    do {
        if (g_nfc_a->wakeup(picc.atqa)) {
            seen = true;
            break;
        }
    } while (millis() - start < timeout_ms);

    if (!seen) {
        g_have_last = false;   // the card was taken away
        return NFC_SCAN_NONE;
    }

    if (!g_nfc_a->select(picc)) {
        // Something answered but could not be selected (a collision, a glitch): keep reporting
        // the card we already know instead of flickering.
        if (g_have_last) {
            out = g_last;
            return NFC_SCAN_FOUND;
        }
        return NFC_SCAN_NONE;
    }

    if (same_uid(picc)) {
        g_nfc_a->deactivate();   // halt it again, it is woken by the next poll
        out = g_last;
        return NFC_SCAN_FOUND;
    }

    // A new card: identify it once. Halt it first so identify() starts from the same state that
    // the library's own detect() leaves a card in; identify() asks the card for more than the SAK
    // byte (GET_VERSION etc.) and halts it again afterwards.
    g_nfc_a->deactivate();
    const bool identified = g_nfc_a->identify(picc);
    g_nfc_a->deactivate();

    g_picc = picc;
    fill_info(g_last, picc, identified);
    memcpy(g_last_uid, picc.uid, sizeof(g_last_uid));
    g_have_last = true;

    out = g_last;
    return NFC_SCAN_FOUND;
}

bool nfc_service_read_block(uint16_t block, const NfcAccess& acc, uint8_t* out, uint8_t* out_len,
                            const char** err) {
    set_err(err, nullptr);

    SpiBusGuard bus;
    if (!prepare_block_io(block, err)) return false;

    bool ok;
    uint8_t len;
    if (g_picc.isMifareClassic()) {
        if (!classic_auth(block, acc, err)) return false;
        ok = g_nfc_a->read16(out, (uint8_t)block);
        len = 16;
    } else {
        ok = g_nfc_a->read4(out, (uint8_t)block);   // one 4-byte page
        len = 4;
    }

    if (!ok) {
        g_active = false;   // the card is probably no longer selected, the next call re-activates it
        set_err(err, "read failed");
        return false;
    }
    if (out_len) *out_len = len;
    return true;
}

bool nfc_service_write_block(uint16_t block, const uint8_t* data, uint8_t len, const NfcAccess& acc,
                             const char** err) {
    set_err(err, nullptr);

    SpiBusGuard bus;
    if (!prepare_block_io(block, err)) return false;

    const bool is_classic = g_picc.isMifareClassic();
    if (len != g_last.unit) {
        set_err(err, is_classic ? "data must be exactly 16 bytes (one MIFARE Classic block)"
                                : "data must be exactly 4 bytes (one page)");
        return false;
    }

    // Protected blocks: refuse up front with a clear message unless the caller forces it.
    if (!acc.force) {
        if (is_classic) {
            if (block == 0) {
                set_err(err, "block 0 is protected (force=true overrides)");
                return false;
            }
            if (classic::is_sector_trailer_block(block)) {
                set_err(err, "sector trailer is protected (force=true overrides)");
                return false;
            }
        } else if (!g_picc.isUserBlock((uint8_t)block)) {
            set_err(err, "page is outside the user area (force=true overrides)");
            return false;
        }
    }

    bool ok;
    if (is_classic) {
        if (!classic_auth(block, acc, err)) return false;
        ok = g_nfc_a->write16((uint8_t)block, data, len, !acc.force);
    } else {
        ok = g_nfc_a->write4((uint8_t)block, data, len, !acc.force);
    }
    if (!ok) {
        g_active = false;
        set_err(err, "write failed");
        return false;
    }

    // Read it back, except for forced writes: trailers don't read back as written (keys are
    // masked) and lock/OTP bytes are not plain storage.
    if (!acc.force) {
        uint8_t back[16] = {};
        const bool rb = is_classic ? g_nfc_a->read16(back, (uint8_t)block)
                                   : g_nfc_a->read4(back, (uint8_t)block);
        if (!rb) {
            g_active = false;
            set_err(err, "written, but the verify read failed");
            return false;
        }
        if (memcmp(back, data, len) != 0) {
            set_err(err, "verify failed: the card holds different data");
            return false;
        }
    }
    return true;
}

void nfc_service_stop() {
    if (g_emulating) {
        nfc_service_emulate_stop();
    }
    if (g_state != State::Ready) return;
    if (g_field_on) {
        SpiBusGuard bus;
        if (g_unit->disableField()) {
            g_field_on = false;
        } else {
            Serial.println("[NFC] failed to disable NFC field");
        }
    }
    g_have_last = false;   // with the field off a card loses power, so it must be identified again
    g_active = false;
    g_auth.valid = false;
    g_auth_fail.valid = false;
}

uint32_t nfc_service_emulate_memory_size(const char* type) {
    using namespace m5::nfc::a;
    Type t = emulate_type_from_name(type);
    if (t == Type::Unknown) return 0;

    PICC picc{};
    const uint8_t dummy_uid[7] = {0x04, 0, 0, 0, 0, 0, 0};
    if (!picc.emulate(t, dummy_uid, 7)) return 0;
    return picc.totalSize();
}

bool nfc_service_emulate_start(const char* type, const uint8_t* uid, uint8_t uid_len,
                               const uint8_t* data, uint32_t data_len, const char** err) {
    set_err(err, nullptr);

    SpiBusGuard bus;
    if (!ensure_init(err)) return false;   // brings g_unit/g_units up in reader mode if not already

    using namespace m5::nfc::a;
    const Type t = emulate_type_from_name(type);
    if (t == Type::Unknown) {
        set_err(err, "this type can't be emulated (only MIFARE Ultralight and NTAG 2xx can)");
        return false;
    }
    if (!uid || !(uid_len == 4 || uid_len == 7)) {
        set_err(err, "UID must be 4 or 7 bytes for this type");
        return false;
    }

    PICC picc{};
    if (!picc.emulate(t, uid, uid_len)) {
        set_err(err, "could not build the emulated tag (bad type/uid)");
        return false;
    }
    const uint32_t needed = picc.totalSize();
    Serial.printf("[NFC-EMU] start: type=%s uid=%s atqa=%04X sak=%02X needed=%u data_len=%u\n",
                  picc.typeAsString().c_str(), picc.uidAsString().c_str(), picc.atqa, picc.sak, needed,
                  (unsigned)data_len);
    if (!data || data_len > needed) {
        set_err(err, "data is longer than this card type's memory");
        return false;
    }

    // The chip can only be a reader or a tag at a time: drop any reader session first.
    if (g_active) {
        g_nfc_a->deactivate();
        g_active = false;
    }
    if (g_emulating) nfc_service_emulate_stop();

    // configureEmulationMode() only disables the wakeup bit - it does NOT clear tx_en/rx_en in
    // REG_OPERATION_CONTROL, which are separate from the targ (initiator/target) bit it does set.
    // If a reader session left tx_en on (enableField() turns it on for polling), the chip would
    // keep driving its own RF field the whole time it's supposedly a passive target, which is
    // exactly why a real reader can sense activity but never completes a read against it.
    // disableField() clears both bits, matching the state a fresh boot into emulation mode starts
    // from (the only way the library's own example runs it).
    g_unit->disableField();

    g_emu_mem.assign(needed, 0);
    memcpy(g_emu_mem.data(), data, data_len);   // rest stays zero-filled if data_len < needed

    if (!g_emu_a) {
        g_emu_a = new (std::nothrow) m5::nfc::EmulationLayerA(*g_unit);
        if (!g_emu_a) return fail(err, "out of memory for NFC emulation");
    }

    auto cfg = g_unit->config();
    cfg.emulation = true;
    g_unit->config(cfg);
    bool mode_ok = g_unit->configureEmulationMode(m5::nfc::NFC::A);
    Serial.printf("[NFC-EMU] configureEmulationMode -> %s\n", mode_ok ? "ok" : "FAILED");
    if (!mode_ok) {
        set_err(err, "failed to switch the chip into emulation mode");
        cfg.emulation = false;
        g_unit->config(cfg);
        g_unit->configureNFCMode(m5::nfc::NFC::A);
        return false;
    }
    g_field_on = false;   // the reader's field-on bookkeeping no longer applies

    bool begin_ok = g_emu_a->begin(picc, g_emu_mem.data(), (uint32_t)g_emu_mem.size());
    Serial.printf("[NFC-EMU] EmulationLayerA::begin -> %s\n", begin_ok ? "ok" : "FAILED");
    if (!begin_ok) {
        set_err(err, "failed to start emulation");
        cfg.emulation = false;
        g_unit->config(cfg);
        g_unit->configureNFCMode(m5::nfc::NFC::A);
        return false;
    }

    g_emulating = true;
    g_emu_last_logged = m5::nfc::EmulationLayerA::State::None;  // fresh session: log its first state too

    g_emu_task_stop = false;
    g_emu_task_exited = false;
    xTaskCreatePinnedToCore(nfc_emu_poll_task, "nfc_emu", 4096, nullptr, 5, &g_emu_task, 0);
    return true;
}

void nfc_service_emulate_update() {
    if (!g_emulating) return;
    SpiBusGuard bus;
    g_units->update();   // a no-op on this board (IRQ pin wired), kept for safety

    m5::nfc::EmulationLayerA::State before = g_emu_a->state();
    g_emu_a->update();
    m5::nfc::EmulationLayerA::State after = g_emu_a->state();
    if (after != g_emu_last_logged) {
        Serial.printf("[NFC-EMU] state %d -> %d  (t=%lu ms)\n", (int)before, (int)after, (unsigned long)millis());
        g_emu_last_logged = after;
    }
}

bool nfc_service_emulate_active() {
    return g_emulating;
}

const char* nfc_service_emulate_state() {
    if (!g_emulating || !g_emu_a) return "";
    switch (g_emu_a->state()) {
        case m5::nfc::EmulationLayerA::State::Off:    return "off";
        case m5::nfc::EmulationLayerA::State::Idle:   return "idle";
        case m5::nfc::EmulationLayerA::State::Ready:  return "ready";
        case m5::nfc::EmulationLayerA::State::Active: return "active";
        case m5::nfc::EmulationLayerA::State::Halt:   return "halt";
        default: return "off";
    }
}

void nfc_service_emulate_stop() {
    if (!g_emulating) return;

    if (g_emu_task) {
        // Ask the poll task to stop and wait for it to actually exit, rather than vTaskDelete()-ing
        // it from here: it might be in the middle of a SpiBusGuard (holding the SPI mutex) at any
        // given moment, and killing a task doesn't run C++ destructors - that would leave the
        // mutex locked forever and silently break the SD card too.
        g_emu_task_stop = true;
        while (!g_emu_task_exited) {
            vTaskDelay(pdMS_TO_TICKS(1));
        }
        g_emu_task = nullptr;
    }

    SpiBusGuard bus;

    if (g_emu_a) g_emu_a->end();

    // See the matching comment in nfc_service_emulate_start(): configureNFCMode() refuses to run
    // at all while tx_en is still set ("Already tx_en"), so this has to happen first.
    g_unit->disableField();

    auto cfg = g_unit->config();
    cfg.emulation = false;
    g_unit->config(cfg);
    bool mode_ok = g_unit->configureNFCMode(m5::nfc::NFC::A);
    Serial.printf("[NFC-EMU] stop: configureNFCMode -> %s\n", mode_ok ? "ok" : "FAILED");

    g_emulating = false;
    g_emu_mem.clear();
    g_emu_mem.shrink_to_fit();

    // Reader state was left behind when emulation started: force a fresh scan next time. Field:
    // configure_nfc_a() (run by configureNFCMode() above) already finishes by properly turning the
    // field back on via nfc_initial_field_on() - the real ISO14443-A sequence, not the simpler
    // enableField(). Marking it "on" here when that succeeded avoids the next scan() calling
    // enableField() on top of it, which would stop and crudely re-raise an already-correctly-
    // -initialized field instead of leaving it alone - very plausibly why scanning stopped seeing
    // any card after a session that included emulation. If the switch itself failed, falling back
    // to false at least gives the old enableField() path a chance to recover.
    g_have_last = false;
    g_active = false;
    g_field_on = mode_ok;
}

// Based on the M5Unit-NFC library's own Emulation example (same as ../nfc_emu_test), with ONE
// change: setup() boots into plain reader mode first, runs a brief reader session (enableField(),
// a short wait, nothing more - no actual card access needed), then switches into emulation at
// runtime the same way nfc_service_emulate_start() in the main firmware does. Everything else -
// the tight native loop() polling emu_a.update() every iteration, the PICC/UID/memory, the timing
// - is unchanged from the version that already worked. If this ALSO fails to be read by a phone,
// that pins the bug on the runtime mode-switch itself; if it still works, the bug is somewhere in
// how the main firmware drives update() (its Lua-call cadence), not the mode switch.
#define USING_CAP_CC1101

#include <M5Unified.h>
#include <M5UnitUnified.h>
#include <M5UnitUnifiedNFC.h>
#include <M5Utility.h>
#include <wiring/m5_unit_unified_wiring.hpp>
#include <vector>
#include <algorithm>
#include <cstring>

using namespace m5::nfc;
using namespace m5::nfc::a;
using namespace m5::nfc::a::mifare;
using namespace m5::nfc::a::mifare::classic;

namespace {
auto& lcd = M5.Display;
m5::unit::UnitUnified Units;
m5::unit::CapCC1101NFC unit{};  // CapCC1101 (SPI)

class EmulationLayerACounter : public EmulationLayerA {
public:
    using EmulationLayerA::EmulationLayerA;

    virtual State receive_callback(const uint8_t* rx, const uint32_t rx_len) override
    {
        const auto t           = emulatePICC().type;
        const bool has_counter = (t == Type::NTAG_213 || t == Type::NTAG_215 || t == Type::NTAG_216);
        if (has_counter && rx_len == 2 && static_cast<Command>(rx[0]) == Command::READ_CNT) {
            ++_counter;
            const uint8_t res[3] = {static_cast<uint8_t>(_counter & 0xFF), static_cast<uint8_t>((_counter >> 8) & 0xFF),
                                    static_cast<uint8_t>((_counter >> 16) & 0xFF)};
            M5.Log.printf("READ_CNT:%u\n", _counter);
            return transmit(res, sizeof(res), 2) ? State::Active : State::Idle;
        }
        return EmulationLayerA::receive_callback(rx, rx_len);
    }

private:
    uint32_t _counter{};
};

EmulationLayerACounter emu_a{unit};

PICC picc{};

constexpr Type type{Type::NTAG_213};
constexpr uint8_t uid[] = {0x99, 0x88, 0x77, 0x66, 0x55, 0x44, 0x33};
uint8_t picc_memory[]   = {
    0x00, 0x00, 0x00, 0x00,  //
    0x00, 0x00, 0x00, 0x00,  //
    0x00, 0x48, 0x00, 0x00,  //
    0xE1, 0x10, 0x12, 0x00,  //
    0x01, 0x03, 0xA0, 0x0C,  //
    0x34, 0x03, 0x58, 0x91,  //
    0x01, 0x0D, 0x55, 0x04,  //
    0x6D, 0x35, 0x73, 0x74,  //
    0x61, 0x63, 0x6B, 0x2E,  //
    0x63, 0x6F, 0x6D, 0x2F,  //
    0x11, 0x01, 0x11, 0x54,  //
    0x02, 0x7A, 0x68, 0xE4,  //
    0xBD, 0xA0, 0xE5, 0xA5,  //
    0xBD, 0x20, 0x4D, 0x35,  //
    0x53, 0x74, 0x61, 0x63,  //
    0x6B, 0x11, 0x01, 0x10,  //
    0x54, 0x02, 0x65, 0x6E,  //
    0x48, 0x65, 0x6C, 0x6C,  //
    0x6F, 0x20, 0x4D, 0x35,  //
    0x53, 0x74, 0x61, 0x63,  //
    0x6B, 0x51, 0x01, 0x1A,  //
    0x54, 0x02, 0x6A, 0x61,  //
    0xE3, 0x81, 0x93, 0xE3,  //
    0x82, 0x93, 0xE3, 0x81,  //
    0xAB, 0xE3, 0x81, 0xA1,  //
    0xE3, 0x81, 0xAF, 0x20,  //
    0x4D, 0x35, 0x53, 0x74,  //
    0x61, 0x63, 0x6B, 0xFE,  //
    0x00, 0x00, 0x00, 0x00,  //
    0x00, 0x00, 0x00, 0x00,  //
    0x00, 0x00, 0x00, 0x00,  //
    0x00, 0x00, 0x00, 0x00,  //
    0x00, 0x00, 0x00, 0x00,  //
    0x00, 0x00, 0x00, 0x00,  //
    0x00, 0x00, 0x00, 0x00,  //
    0x00, 0x00, 0x00, 0x00,  //
    0x00, 0x00, 0x00, 0x00,  //
    0x00, 0x00, 0x00, 0x00,  //
    0x00, 0x00, 0x00, 0x00,  //
    0x00, 0x00, 0x00, 0x00,  //
    0x00, 0x00, 0x00, 0xBD,  //
    0x02, 0x00, 0x00, 0xFF,  //
    0x00, 0x00, 0x00, 0x00,  //
    0x00, 0x00, 0x00, 0x00,  //
    0x00, 0x00, 0x00, 0x00,  //
};

uint8_t bcc8(const uint8_t* p, const uint8_t len, const uint8_t init = 0)
{
    uint8_t v = init;
    for (uint_fast8_t i = 0; i < len; ++i) v ^= p[i];
    return v;
}

uint8_t picc_memory_seen[sizeof(picc_memory)]{};

void dump_emulated_memory(const bool only_changed)
{
    constexpr uint16_t BLOCK_SIZE{4};
    const uint16_t blocks = (sizeof(picc_memory) + BLOCK_SIZE - 1) / BLOCK_SIZE;
    uint16_t shown{};
    M5.Log.printf("==== Emulated memory (%s) ====\n", only_changed ? "changed since the last hold" : "all");
    for (uint16_t blk = 0; blk < blocks; ++blk) {
        const uint16_t offset = blk * BLOCK_SIZE;
        const uint16_t len    = std::min<uint16_t>(BLOCK_SIZE, sizeof(picc_memory) - offset);
        if (only_changed && memcmp(picc_memory + offset, picc_memory_seen + offset, len) == 0) continue;
        M5.Log.printf("[%03X]:", offset);
        for (uint16_t i = 0; i < len; ++i) M5.Log.printf("%02X ", picc_memory[offset + i]);
        M5.Log.printf("\n");
        ++shown;
    }
    if (only_changed) {
        if (!shown) M5.Log.printf("No block has changed\n");
        memcpy(picc_memory_seen, picc_memory, sizeof(picc_memory));
    }
}

void embed_uid(uint8_t mem[9], const uint8_t uid[7])
{
    memcpy(mem, uid, 3);
    mem[3] = bcc8(uid, 3, 0x88 /* CT */);
    memcpy(mem + 4, uid + 3, 4);
    mem[8] = bcc8(uid + 3, 4);
}

constexpr uint16_t color_table[] = {TFT_BLACK, TFT_RED, TFT_BLUE, TFT_YELLOW, TFT_GREEN, TFT_MAGENTA};
constexpr const char* state_table[] = {"-", "O", "I", "R", "A", "H"};
constexpr uint16_t COLOR_EMULATING = TFT_DARKGREEN;
constexpr uint16_t COLOR_FAILED    = TFT_RED;
constexpr uint32_t TONE_DONE       = 4000;
constexpr uint32_t TONE_FAILED     = 300;

}  // namespace

void setup()
{
    M5.begin();
    M5.setTouchButtonHeightByRatio(100);
    if (lcd.height() > lcd.width()) lcd.setRotation(1);
    lcd.setFont(&fonts::Font2);

    // --- Step 1: boot into plain READER mode, same as the main firmware's ensure_init() ---
    auto cfg = unit.config();
    cfg.emulation = false;
    cfg.mode      = NFC::A;
    unit.config(cfg);

    // SPI mode 1 (CPOL=0, CPHA=1).
    bool unit_ready = m5::unit::wiring::addSPI(Units, unit, 10000000, 1) && Units.begin();
    if (!unit_ready) {
        M5_LOGE("Failed to begin");
        m5::unit::wiring::failStop();
    }
    M5_LOGI("M5UnitUnified initialized (reader mode)");

    // --- Step 2: a brief reader session, like the main firmware's nfc.scan() would leave behind
    //     (enableField() turns tx_en+rx_en on; the main firmware calls this on every scan) ---
    bool field_ok = unit.enableField();
    M5_LOGI("enableField (simulated reader session) -> %s", field_ok ? "ok" : "FAILED");
    delay(200);

    // --- Step 3: switch into emulation AT RUNTIME, exactly like nfc_service_emulate_start() ---
    bool disable_ok = unit.disableField();
    M5_LOGI("disableField before switch -> %s", disable_ok ? "ok" : "FAILED");

    cfg           = unit.config();
    cfg.emulation = true;
    unit.config(cfg);
    bool mode_ok = unit.configureEmulationMode(NFC::A);
    M5_LOGI("configureEmulationMode -> %s", mode_ok ? "ok" : "FAILED");

    lcd.startWrite();
    bool emulating{};
    if (mode_ok && picc.emulate(type, uid, sizeof(uid))) {
        embed_uid(picc_memory, uid);
        memcpy(picc_memory_seen, picc_memory, sizeof(picc_memory));
        emulating = emu_a.begin(picc, picc_memory, sizeof(picc_memory));
    }
    M5_LOGI("EmulationLayerA::begin -> %s", emulating ? "ok" : "FAILED");

    if (emulating) {
        lcd.fillScreen(COLOR_EMULATING);
        lcd.setCursor(0, 16);
        const auto& e_picc = emu_a.emulatePICC();
        M5.Log.printf("Emulation:%s %s ATQA:%04X SAK:%u\n", e_picc.typeAsString().c_str(), e_picc.uidAsString().c_str(),
                      e_picc.atqa, e_picc.sak);
        lcd.printf("%s\n%s\nATQA:%04X SAK:%u", e_picc.typeAsString().c_str(), e_picc.uidAsString().c_str(), e_picc.atqa,
                   e_picc.sak);
        M5.Speaker.tone(TONE_DONE, 30);
    } else {
        lcd.fillScreen(COLOR_FAILED);
        lcd.setCursor(0, 16);
        lcd.printf("FAILED: see Serial log");
        M5_LOGE("Failed to start the emulation (see which step above failed)");
        M5.Speaker.tone(TONE_FAILED, 200);
    }
    lcd.fillRect(0, 0, 32, 16, color_table[0]);
    lcd.drawString(state_table[0], 0, 0);
    lcd.endWrite();
}

void loop()
{
    M5.update();
    Units.update();
    emu_a.update();  // Need call in loop

    if (M5.BtnA.wasClicked()) {
        dump_emulated_memory(false);
    } else if (M5.BtnA.wasHold()) {
        dump_emulated_memory(true);
    }

    static EmulationLayerA::State latest{};
    auto state = emu_a.state();
    if (latest != state) {
        latest = state;
        lcd.startWrite();
        lcd.fillRect(0, 0, 32, 16, color_table[m5::stl::to_underlying(state)]);
        lcd.drawString(state_table[m5::stl::to_underlying(state)], 0, 0);
        lcd.endWrite();
    }
}

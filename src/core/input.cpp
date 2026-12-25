#include "input.h"
#include "power.h"
#include "pins.h"
#include <M5Cardputer.h>
#include <utility/Adafruit_TCA8418/Adafruit_TCA8418.h>
#include <vector>

static constexpr uint32_t SG_KB_INT_STUCK_MS = 500;

static Adafruit_TCA8418& keyboard_controller() {
    static Adafruit_TCA8418 controller;
    return controller;
}

static void input_configure_keyboard_interrupts() {
    auto& controller = keyboard_controller();
    uint8_t config = controller.readRegister8(TCA8418_REG_CFG);
    config &= (uint8_t)~TCA8418_REG_CFG_GPI_IEN;
    config |= TCA8418_REG_CFG_KE_IEN;
    controller.writeRegister8(TCA8418_REG_CFG, config);

    controller.readRegister8(TCA8418_REG_GPIO_INT_STAT_1);
    controller.readRegister8(TCA8418_REG_GPIO_INT_STAT_2);
    controller.readRegister8(TCA8418_REG_GPIO_INT_STAT_3);
    controller.writeRegister8(TCA8418_REG_INT_STAT, TCA8418_REG_STAT_GPI_INT);
}

void input_init() {
    if (M5.getBoard() != m5::board_t::board_M5CardputerADV) {
        return;
    }

    input_configure_keyboard_interrupts();
}

static void input_recover_stuck_keyboard() {
    Serial.println("[INPUT] keyboard IRQ stuck low; resetting ADV reader");
    detachInterrupt(digitalPinToInterrupt(SG_PIN_KB_INT));
    M5Cardputer.Keyboard.begin();
    input_configure_keyboard_interrupts();
    M5Cardputer.Keyboard.updateKeysState();
}

char input_read() {
    static std::vector<Point2D_t> previous_keys;
    static uint32_t last_health_report = 0;
    static uint32_t kb_int_low_since = 0;
    static bool tracking_kb_int_low = false;

    const uint32_t now = millis();
    const bool is_adv = M5.getBoard() == m5::board_t::board_M5CardputerADV;
    int kb_int = HIGH;

    if (is_adv) {
        kb_int = digitalRead(SG_PIN_KB_INT);
        if (kb_int == LOW) {
            if (!tracking_kb_int_low) {
                kb_int_low_since = now;
                tracking_kb_int_low = true;
            } else if (now - kb_int_low_since >= SG_KB_INT_STUCK_MS) {
                input_recover_stuck_keyboard();
                tracking_kb_int_low = false;
                kb_int = digitalRead(SG_PIN_KB_INT);
            }
        } else {
            tracking_kb_int_low = false;
        }
    }

    const bool changed = M5Cardputer.Keyboard.isChange();
    const auto& keys = M5Cardputer.Keyboard.keyList();
    const bool key_list_changed = keys != previous_keys;
    previous_keys = keys;

    if (is_adv && now - last_health_report >= 1000) {
        Serial.printf("[INPUT] health: kb_int=%d keys=%u\n",
                      kb_int,
                      (unsigned)keys.size());
        last_health_report = now;
    }

    if (key_list_changed && !changed) {
        Serial.printf("[INPUT] key list changed but isChange() was false (keys=%u)\n",
                      (unsigned)keys.size());
    }

    if (!changed) {
        return 0;
    }

    Serial.printf("[INPUT] key state changed (keys=%u):", (unsigned)keys.size());
    for (const auto& key : keys) {
        Serial.printf(" (%d,%d)", key.x, key.y);
    }
    Serial.println();

    power_note_activity();   // any key event restarts the auto-sleep timer

    if (!M5Cardputer.Keyboard.isPressed()) {
        Serial.println("[INPUT] all keys released");
        return 0;
    }

    auto status = M5Cardputer.Keyboard.keysState();
    char result = 0;

    // Enter
    if (status.enter) {
        result = '\r';
    } else if (status.opt) {
        result = SG_KEY_OPT;
    } else if (status.del) {
        result = '\b';
    } else if (status.fn && !status.word.empty() && status.word[0] == '`') {
        // Escape: Fn + `.
        result = '\n';
    } else if (status.fn && !status.word.empty()) {
        // Volume: Fn + - / Fn + = (the + sign lives on the = key, so accept both).
        char c = status.word[0];
        if (c == '=' || c == '+') {
            result = SG_KEY_VOL_UP;
        } else if (c == '-' || c == '_') {
            result = SG_KEY_VOL_DOWN;
        } else {
            result = status.word[0];
        }
    } else if (!status.word.empty()) {
        result = status.word[0];
    }

    //Serial.printf("[INPUT] fn=%d word_size=%u word0=0x%02X -> key=0x%02X\n",
    //              status.fn,
    //              (unsigned)status.word.size(),
    //              status.word.empty() ? 0 : (unsigned char)status.word[0],
    //              (unsigned char)result);
    return result;
}

#include "input.h"
#include "power.h"
#include "pins.h"
#include <M5Cardputer.h>
#include <utility/Adafruit_TCA8418/Adafruit_TCA8418.h>
#include <algorithm>
#include <memory>
#include <vector>

static constexpr uint32_t SG_KB_INT_STUCK_MS = 500;

class PollingTCA8418KeyboardReader : public KeyboardReader {
public:
    void begin() override {
        _controller.reset(new Adafruit_TCA8418());
        if (!_controller->begin()) {
            Serial.println("[INPUT] failed to initialize TCA8418");
            return;
        }

        _controller->matrix(7, 8);
        _controller->flush();
        pinMode(SG_PIN_KB_INT, INPUT);
        attachInterruptArg(digitalPinToInterrupt(SG_PIN_KB_INT), interrupt_handler, this, CHANGE);
        _controller->enableInterrupts();
    }

    void update() override {
        if (!_controller || (!_interrupt_pending && digitalRead(SG_PIN_KB_INT) != LOW)) {
            return;
        }

        _interrupt_pending = true;
        for (int round = 0; round < 8; ++round) {
            bool consumed_event = false;
            for (int i = 0; i < 16; ++i) {
                const uint8_t event = _controller->getEvent();
                if (event == 0) {
                    break;
                }
                consumed_event = true;
                update_key_list(event);
            }

            _controller->writeRegister8(TCA8418_REG_INT_STAT, TCA8418_REG_STAT_K_INT);
            const uint8_t int_status = _controller->readRegister8(TCA8418_REG_INT_STAT);
            if ((int_status & TCA8418_REG_STAT_K_INT) == 0 &&
                digitalRead(SG_PIN_KB_INT) != LOW) {
                _interrupt_pending = false;
                return;
            }
            if (!consumed_event) {
                break;
            }
        }
    }

private:
    static void IRAM_ATTR interrupt_handler(void* arg) {
        static_cast<PollingTCA8418KeyboardReader*>(arg)->_interrupt_pending = true;
    }

    void update_key_list(uint8_t event) {
        const int key_index = (event & 0x7F) - 1;
        if (key_index < 0) {
            return;
        }

        const int controller_row = key_index / 10;
        const int controller_col = key_index % 10;
        if (controller_row > 6 || controller_col > 7) {
            return;
        }

        Point2D_t point;
        point.x = controller_row * 2 + (controller_col > 3 ? 1 : 0);
        point.y = (controller_col + 4) % 4;

        auto it = std::find(_key_list.begin(), _key_list.end(), point);
        if (event & 0x80) {
            if (it == _key_list.end()) {
                _key_list.push_back(point);
            }
        } else if (it != _key_list.end()) {
            _key_list.erase(it);
        }
    }

    std::unique_ptr<Adafruit_TCA8418> _controller;
    volatile bool _interrupt_pending = false;
};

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

    detachInterrupt(digitalPinToInterrupt(SG_PIN_KB_INT));
    M5Cardputer.Keyboard.begin(
        std::unique_ptr<KeyboardReader>(new PollingTCA8418KeyboardReader()));
    input_configure_keyboard_interrupts();
}

static void input_recover_stuck_keyboard() {
    Serial.println("[INPUT] keyboard IRQ stuck low; resetting ADV reader");
    detachInterrupt(digitalPinToInterrupt(SG_PIN_KB_INT));
    M5Cardputer.Keyboard.begin(
        std::unique_ptr<KeyboardReader>(new PollingTCA8418KeyboardReader()));
    input_configure_keyboard_interrupts();
    M5Cardputer.Keyboard.updateKeysState();
}

char input_read() {
    static std::vector<Point2D_t> previous_keys;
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

    const bool library_changed = M5Cardputer.Keyboard.isChange();
    const auto& keys = M5Cardputer.Keyboard.keyList();
    const bool key_list_changed = keys != previous_keys;
    previous_keys = keys;
    const bool changed = library_changed || key_list_changed;

    if (!changed) {
        return 0;
    }

    power_note_activity();   // any key event restarts the auto-sleep timer

    if (!M5Cardputer.Keyboard.isPressed()) {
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

    return result;
}

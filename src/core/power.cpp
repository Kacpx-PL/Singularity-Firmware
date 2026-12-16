#include "power.h"
#include "config.h"
#include "pins.h"
#include "menu.h"
#include "../modules/sound/sound_service.h"
#include "../modules/nfc/nfc_service.h"
#include "../modules/usb/usb_service.h"
#include <M5Cardputer.h>
#include <soc/usb_serial_jtag_reg.h>
#include <utility/Adafruit_TCA8418/Adafruit_TCA8418.h>
#include <driver/gpio.h>
#include <esp_sleep.h>

// While asleep the chip also wakes by itself this often and polls the keyboard. Normally the
// keyboard controller's INT line wakes it instantly; this is the safety net, so a missed interrupt
// can never leave the device dark. The keyboard controller keeps key events in its own FIFO, so a
// quick tap is not lost between two polls.
#define SG_SLEEP_POLL_MS 500

static uint32_t g_last_activity = 0;
static bool g_sleep_requested = false;
static SleepWake g_requested_wake = SLEEP_WAKE_ANY;
static bool g_fn_down = false;   // Fn state as seen by the wake-key filter
static int32_t g_app_timeout = -1;   // per-app override in minutes, -1 = none

void power_set_app_timeout(uint32_t minutes) {
    g_app_timeout = (int32_t)(minutes > SG_SLEEP_MINUTES_MAX ? SG_SLEEP_MINUTES_MAX : minutes);
    g_last_activity = millis();   // changing the timeout counts as activity
}

void power_clear_app_timeout() {
    g_app_timeout = -1;
}

uint32_t power_effective_timeout_min() {
    if (g_app_timeout >= 0) return (uint32_t)g_app_timeout;   // only ever set by a running app
    return menu_app_open() ? APP_SLEEP_TIMEOUT_MIN : SLEEP_TIMEOUT_MIN;
}

// The USB Serial/JTAG port (Serial) is clock-gated during light sleep, so the host loses the port and
// the driver's state goes stale. After waking, shut the driver down, bounce the USB pad so the host
// re-enumerates the device, and start it again. Skipped when TinyUSB (HID) owns the USB port.
static void serial_recover() {
    if (usb_service_started()) return;
    Serial.end();
    CLEAR_PERI_REG_MASK(USB_SERIAL_JTAG_CONF0_REG, USB_SERIAL_JTAG_USB_PAD_ENABLE);
    delay(100);
    SET_PERI_REG_MASK(USB_SERIAL_JTAG_CONF0_REG, USB_SERIAL_JTAG_USB_PAD_ENABLE);
    Serial.begin(115200);
}

void power_init() {
    g_last_activity = millis();
    g_sleep_requested = false;
}

void power_note_activity() {
    g_last_activity = millis();
}

void power_request_sleep(SleepWake wake) {
    g_requested_wake = wake;
    g_sleep_requested = true;
}

// ---------------------------------------------------------------------------------------------
// Keyboard reading while asleep
//
// The M5Cardputer library only reads the keyboard when its interrupt handler has fired while the
// CPU was running, which it can't do during light sleep. So while asleep the TCA8418 keyboard
// controller (Cardputer-ADV) is read directly. Its FIFO holds one event per key press/release.
// ---------------------------------------------------------------------------------------------

static Adafruit_TCA8418& tca() {
    static Adafruit_TCA8418 dev;   // default address 0x34 on the internal I2C bus
    return dev;
}

// Same mapping as the library's TCA8418KeyboardReader (get_key_event_raw + remap), but returns the
// key's character instead of a matrix position. false for "no event" and non-keyboard events.
static bool decode_key_event(uint8_t e, bool& press, uint8_t& key) {
    if (e == 0) return false;
    press = (e & 0x80) != 0;
    int n = (int)(e & 0x7F) - 1;
    if (n < 0) return false;
    int trow = n / 10;
    int tcol = n % 10;
    if (trow > 6 || tcol > 7) return false;   // outside the Cardputer's 14x4 key matrix
    int x = trow * 2 + (tcol > 3 ? 1 : 0);
    int y = tcol % 4;
    key = (uint8_t)_key_value_map[y][x].value_first;
    return true;
}

// Does this key event wake the device in the given mode? Also tracks whether Fn is held, which is
// what tells ESC (Fn + `) apart from a plain `.
static bool wake_match(SleepWake mode, bool press, uint8_t key) {
    if (key == (uint8_t)KEY_FN) {
        g_fn_down = press;
        return press && mode == SLEEP_WAKE_ANY;
    }
    if (!press) return false;                      // releases never wake the device
    if (mode == SLEEP_WAKE_ANY) return true;
    if (key != '`') return false;
    return (mode == SLEEP_WAKE_ESC) == g_fn_down;  // ESC needs Fn held, the plain key needs it not held
}

// Reads every pending key event and releases the controller's INT line. With detect == false the
// events are only consumed (used right before going to sleep). Returns true if a wake key was seen.
static bool kb_drain_adv(SleepWake mode, bool detect) {
    Adafruit_TCA8418& t = tca();
    bool wake = false;
    for (int round = 0; round < 8; round++) {
        for (int i = 0; i < 16; i++) {
            uint8_t e = t.getEvent();
            if (e == 0) break;
            bool press = false;
            uint8_t key = 0;
            if (decode_key_event(e, press, key) && wake_match(mode, press, key) && detect) {
                wake = true;
            }
        }
        // Clear the interrupt flag, the same way the library does; it stays set while events remain.
        t.writeRegister8(TCA8418_REG_INT_STAT, 1);
        if ((t.readRegister8(TCA8418_REG_INT_STAT) & 0x01) == 0) break;
    }
    return wake;
}

// Original Cardputer (no TCA8418): the library scans the key matrix itself on every update().
static bool kb_poll_generic(SleepWake mode) {
    M5Cardputer.update();
    if (!M5Cardputer.Keyboard.isPressed()) return false;
    if (mode == SLEEP_WAKE_ANY) return true;

    auto& st = M5Cardputer.Keyboard.keysState();
    bool tick = false;
    for (char c : st.word) {
        if (c == '`' || c == '~') tick = true;
    }
    return tick && (st.fn == (mode == SLEEP_WAKE_ESC));
}

// While asleep the library did not see the key events, so its idea of which keys are down may be
// stale (a key released during sleep would look held forever). Everything is "released" on wake.
static void kb_reset_library_state() {
    const_cast<std::vector<Point2D_t>&>(M5Cardputer.Keyboard.keyList()).clear();
    M5Cardputer.Keyboard.updateKeysState();
}

// ---------------------------------------------------------------------------------------------

void power_sleep_now(SleepWake mode) {
    const bool adv = (M5.getBoard() == m5::board_t::board_M5CardputerADV);
    const gpio_num_t kb_int = (gpio_num_t)SG_PIN_KB_INT;

    Serial.println("[PWR] sleeping");

    sound_stop();   // never sleep with a tone running

    uint8_t brightness = M5Cardputer.Display.getBrightness();
    if (brightness == 0) brightness = 128;
    M5Cardputer.Display.waitDisplay();
    M5Cardputer.Display.setBrightness(0);
    M5Cardputer.Display.sleep();

    // Fn may already be held (e.g. sleep was triggered with Fn + `); start from the real state.
    g_fn_down = M5Cardputer.Keyboard.keysState().fn;
    if (adv) kb_drain_adv(mode, false);   // INT must be released, or sleep would end immediately

    bool woke = false;
    while (!woke) {
        if (adv) {
            gpio_intr_disable(kb_int);   // the library's edge interrupt must not fire on the level wake-up
            gpio_wakeup_enable(kb_int, GPIO_INTR_LOW_LEVEL);   // TCA8418 INT is active low
            esp_sleep_enable_gpio_wakeup();
        }
        esp_sleep_enable_timer_wakeup((uint64_t)SG_SLEEP_POLL_MS * 1000ULL);

        esp_err_t err = esp_light_sleep_start();

        if (adv) {
            gpio_wakeup_disable(kb_int);
            gpio_set_intr_type(kb_int, GPIO_INTR_ANYEDGE);   // what the library's keyboard reader uses
            gpio_intr_enable(kb_int);
        }
        esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);

        if (err != ESP_OK) {
            delay(SG_SLEEP_POLL_MS);   // light sleep refused: at least stay dark and keep polling
        }

        woke = adv ? kb_drain_adv(mode, true) : kb_poll_generic(mode);
    }

    kb_reset_library_state();
    M5Cardputer.Display.wakeup();
    delay(120);   // the panel needs ~120 ms after leaving sleep before it accepts commands
    M5Cardputer.Display.setBrightness(brightness);

    g_last_activity = millis();
    serial_recover();
    Serial.println("[PWR] woke up");
}

void power_tick() {
    // A held key counts as activity too (games that hold a direction for minutes).
    // Don't use isChange() here: it has side effects that input_read() relies on.
    if (M5Cardputer.Keyboard.isPressed()) {
        g_last_activity = millis();
    }

    if (g_sleep_requested) {
        g_sleep_requested = false;
        power_sleep_now(g_requested_wake);
        return;
    }

    uint32_t timeout_min = power_effective_timeout_min();
    if (timeout_min == 0) return;

    // NFC emulation needs the main loop running to answer a reader: never sleep under it.
    if (nfc_service_emulate_active()) {
        g_last_activity = millis();
        return;
    }

    if ((uint32_t)(millis() - g_last_activity) >= timeout_min * 60000UL) {
        power_sleep_now(SLEEP_WAKE_ANY);
    }
}

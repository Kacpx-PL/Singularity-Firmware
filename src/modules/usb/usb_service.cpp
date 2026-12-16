#include "usb_service.h"

#include <Arduino.h>
#include <USB.h>
#include <USBHID.h>
#include "tusb.h"
#include <cstdlib>
#include <cstring>
#include <strings.h>   // strcasecmp

// HID report IDs (one report ID per function, all in a single HID interface)
#define SG_HID_ID_KEYBOARD  1
#define SG_HID_ID_MOUSE     2
#define SG_HID_ID_CONSUMER  3

// HID modifier bits
#define MOD_LCTRL   0x01
#define MOD_LSHIFT  0x02
#define MOD_LALT    0x04
#define MOD_LGUI    0x08
#define MOD_RCTRL   0x10
#define MOD_RSHIFT  0x20
#define MOD_ALTGR   0x40   // right alt
#define MOD_RGUI    0x80

// ---------------------------------------------------------------------------
// HID report descriptor: keyboard (8-byte report), mouse (4 bytes), consumer control (2 bytes)
// ---------------------------------------------------------------------------
static const uint8_t kReportDescriptor[] = {
    // ---- Keyboard, report ID 1: [modifiers, reserved, key x6] in; [LEDs] out ----
    0x05, 0x01,                     // Usage Page (Generic Desktop)
    0x09, 0x06,                     // Usage (Keyboard)
    0xA1, 0x01,                     // Collection (Application)
    0x85, SG_HID_ID_KEYBOARD,       //   Report ID
    0x05, 0x07,                     //   Usage Page (Keyboard/Keypad)
    0x19, 0xE0, 0x29, 0xE7,         //   Usage Min/Max: left ctrl .. right gui
    0x15, 0x00, 0x25, 0x01,         //   Logical Min/Max: 0..1
    0x75, 0x01, 0x95, 0x08,         //   8 x 1 bit
    0x81, 0x02,                     //   Input (Data, Var, Abs): modifier byte
    0x95, 0x01, 0x75, 0x08,         //   1 x 8 bit
    0x81, 0x01,                     //   Input (Const): reserved byte
    0x05, 0x08,                     //   Usage Page (LEDs)
    0x19, 0x01, 0x29, 0x05,         //   Usage Min/Max: num, caps, scroll, compose, kana
    0x95, 0x05, 0x75, 0x01,         //   5 x 1 bit
    0x91, 0x02,                     //   Output (Data, Var, Abs): LED bits
    0x95, 0x01, 0x75, 0x03,         //   1 x 3 bit
    0x91, 0x01,                     //   Output (Const): LED padding
    0x05, 0x07,                     //   Usage Page (Keyboard/Keypad)
    0x15, 0x00, 0x26, 0xFF, 0x00,   //   Logical Min/Max: 0..255
    0x19, 0x00, 0x2A, 0xFF, 0x00,   //   Usage Min/Max: 0..255
    0x95, 0x06, 0x75, 0x08,         //   6 x 8 bit
    0x81, 0x00,                     //   Input (Data, Array): pressed keys
    0xC0,                           // End Collection

    // ---- Mouse, report ID 2: [buttons, x, y, wheel] ----
    0x05, 0x01,                     // Usage Page (Generic Desktop)
    0x09, 0x02,                     // Usage (Mouse)
    0xA1, 0x01,                     // Collection (Application)
    0x85, SG_HID_ID_MOUSE,          //   Report ID
    0x09, 0x01,                     //   Usage (Pointer)
    0xA1, 0x00,                     //   Collection (Physical)
    0x05, 0x09,                     //     Usage Page (Buttons)
    0x19, 0x01, 0x29, 0x05,         //     Usage Min/Max: button 1..5
    0x15, 0x00, 0x25, 0x01,         //     Logical Min/Max: 0..1
    0x95, 0x05, 0x75, 0x01,         //     5 x 1 bit
    0x81, 0x02,                     //     Input (Data, Var, Abs): buttons
    0x95, 0x01, 0x75, 0x03,         //     1 x 3 bit
    0x81, 0x01,                     //     Input (Const): padding
    0x05, 0x01,                     //     Usage Page (Generic Desktop)
    0x09, 0x30, 0x09, 0x31,         //     Usage X, Usage Y
    0x09, 0x38,                     //     Usage Wheel
    0x15, 0x81, 0x25, 0x7F,         //     Logical Min/Max: -127..127
    0x75, 0x08, 0x95, 0x03,         //     3 x 8 bit
    0x81, 0x06,                     //     Input (Data, Var, Rel)
    0xC0,                           //   End Collection
    0xC0,                           // End Collection

    // ---- Consumer control, report ID 3: [usage lo, usage hi] ----
    0x05, 0x0C,                     // Usage Page (Consumer)
    0x09, 0x01,                     // Usage (Consumer Control)
    0xA1, 0x01,                     // Collection (Application)
    0x85, SG_HID_ID_CONSUMER,       //   Report ID
    0x15, 0x00, 0x26, 0xFF, 0x03,   //   Logical Min/Max: 0..0x03FF
    0x19, 0x00, 0x2A, 0xFF, 0x03,   //   Usage Min/Max: 0..0x03FF
    0x75, 0x10, 0x95, 0x01,         //   1 x 16 bit
    0x81, 0x00,                     //   Input (Data, Array)
    0xC0                            // End Collection
};

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------
static bool s_started = false;
static UsbLayout s_layout = USB_LAYOUT_US;
static volatile uint8_t s_leds = 0;   // written from the TinyUSB task, read from the main loop

// Held keyboard / mouse state. Every queued report is a snapshot of this at queue time.
static uint8_t s_mods = 0;
static uint8_t s_keys[6] = {0, 0, 0, 0, 0, 0};
static uint8_t s_buttons = 0;

// Report queue (allocated on first begin so apps that never use USB pay no RAM for it)
struct UsbReport {
    uint8_t id;
    uint8_t len;
    uint8_t data[8];
};
static constexpr uint16_t QUEUE_LEN = 512;
static UsbReport* s_queue = nullptr;
static uint16_t s_head = 0;    // next free slot
static uint16_t s_tail = 0;    // next report to send
static uint16_t s_count = 0;

// Created inside usb_service_begin(), not at boot: constructing a USBHID object can register the HID
// interface with TinyUSB, and that must never happen in a boot that doesn't use HID (e.g. MSC mode).
static USBHID* s_hid = nullptr;

class SgHidDevice : public USBHIDDevice {
public:
    uint16_t _onGetDescriptor(uint8_t* dst) override {
        memcpy(dst, kReportDescriptor, sizeof(kReportDescriptor));
        return (uint16_t)sizeof(kReportDescriptor);
    }

    // Host -> device: keyboard LED state (num/caps/scroll lock) changed.
    void _onOutput(uint8_t report_id, const uint8_t* buffer, uint16_t len) override {
        if (!buffer || len == 0) return;
        if (len >= 2 && buffer[0] == SG_HID_ID_KEYBOARD) {
            s_leds = buffer[1];            // some hosts keep the report ID in the payload
        } else if (report_id == SG_HID_ID_KEYBOARD || report_id == 0) {
            s_leds = buffer[0];
        }
    }
};

// ---------------------------------------------------------------------------
// Queue helpers
// ---------------------------------------------------------------------------
static uint16_t queue_free() {
    return (uint16_t)(QUEUE_LEN - s_count);
}

static bool queue_push(uint8_t id, const uint8_t* data, uint8_t len) {
    if (!s_queue || s_count >= QUEUE_LEN || len > 8) return false;
    UsbReport& r = s_queue[s_head];
    r.id = id;
    r.len = len;
    memset(r.data, 0, sizeof(r.data));
    memcpy(r.data, data, len);
    s_head = (uint16_t)((s_head + 1) % QUEUE_LEN);
    s_count++;
    return true;
}

static void clear_state() {
    s_head = s_tail = s_count = 0;
    s_mods = 0;
    memset(s_keys, 0, sizeof(s_keys));
    s_buttons = 0;
}

static bool can_queue() {
    return s_started && s_queue && tud_mounted();
}

// Queue a keyboard report = held state + optional extra (transient) modifiers/key.
static bool push_kbd(uint8_t extra_mods, uint8_t extra_key) {
    uint8_t r[8] = {0};
    r[0] = (uint8_t)(s_mods | extra_mods);
    uint8_t n = 0;
    for (int i = 0; i < 6; i++) {
        if (s_keys[i] && n < 6) r[2 + n++] = s_keys[i];
    }
    if (extra_key && n < 6) r[2 + n++] = extra_key;
    return queue_push(SG_HID_ID_KEYBOARD, r, 8);
}

static bool push_mouse(uint8_t buttons, int8_t dx, int8_t dy, int8_t wheel) {
    uint8_t r[4] = { buttons, (uint8_t)dx, (uint8_t)dy, (uint8_t)wheel };
    return queue_push(SG_HID_ID_MOUSE, r, 4);
}

static bool push_consumer(uint16_t usage) {
    uint8_t r[2] = { (uint8_t)(usage & 0xFF), (uint8_t)(usage >> 8) };
    return queue_push(SG_HID_ID_CONSUMER, r, 2);
}

// ---------------------------------------------------------------------------
// Lifecycle
// ---------------------------------------------------------------------------
bool usb_service_begin() {
    if (s_started) return true;

    if (!s_queue) {
        s_queue = (UsbReport*)malloc(sizeof(UsbReport) * QUEUE_LEN);
        if (!s_queue) return false;
    }
    clear_state();

    // Descriptors are fixed once USB starts: register the device, enable HID, then start TinyUSB.
    static USBHID hid;
    s_hid = &hid;
    static SgHidDevice device;
    static bool device_added = false;
    if (!device_added) {
        hid.addDevice(&device, (uint16_t)sizeof(kReportDescriptor));
        device_added = true;
    }
    hid.begin();

    // Give HID mode its OWN USB identity. If it reused the VID/PID/serial of the built-in
    // USB-Serial/JTAG device (the board default, 303A:1001), Windows would see that device come back
    // with a different descriptor and can fail enumeration ("Device Descriptor Request Failed")
    // until a reboot. 0x5347 is a hobby value, not an allocated PID.
    static char serial_number[20];
    snprintf(serial_number, sizeof(serial_number), "SG%012llX", (unsigned long long)ESP.getEfuseMac());
    USB.VID(0x303A);
    USB.PID(0x5347);
    USB.serialNumber(serial_number);
    USB.manufacturerName("Singularity");
    USB.productName("Singularity Cardputer");
    USB.begin();   // switches G19/G20 from USB-Serial/JTAG to USB-OTG; the host re-enumerates

#if defined(ARDUINO_USB_CDC_ON_BOOT) && ARDUINO_USB_CDC_ON_BOOT && defined(ARDUINO_USB_MODE) && ARDUINO_USB_MODE
    // `Serial` is the hardware CDC, which no longer has a host. Without this, every print into
    // its full ring buffer would stall for the default 100 ms.
    Serial.setTxTimeoutMs(0);
#endif

    s_started = true;
    return true;
}

bool usb_service_started() {
    return s_started;
}

bool usb_service_connected() {
    return s_started && tud_mounted() && !tud_suspended();
}

void usb_service_update() {
    if (!s_started) return;

    // TinyUSB clears its connected flag after a physical unplug. Re-enable the device pull-up
    // so the host can enumerate it again when the cable is reconnected.
    if (!tud_connected()) {
        tud_connect();
    }

    if (!tud_mounted()) {
        // No host (not enumerated yet, or unplugged): drop the queue and the held-key state so
        // stale keystrokes or a "held" key never reach the next host.
        clear_state();
        return;
    }
    if (s_count == 0) return;
    if (tud_suspended()) {
        tud_remote_wakeup();   // lets a key press wake a sleeping PC (only if the host allows it)
        return;
    }

    // Send as many reports as the host will take, but never hog the main loop.
    uint32_t t0 = millis();
    while (s_count && (millis() - t0) < 8) {
        if (!s_hid->ready()) {   // previous report still in flight
            delay(1);
            continue;
        }
        const UsbReport& r = s_queue[s_tail];
        if (!s_hid->SendReport(r.id, r.data, r.len)) break;
        s_tail = (uint16_t)((s_tail + 1) % QUEUE_LEN);
        s_count--;
    }
}

void usb_service_reset_app() {
    if (!s_started) return;
    clear_state();
    if (!tud_mounted()) return;
    // Queue "everything released" so the host never sees a stuck key or button.
    push_kbd(0, 0);
    push_mouse(0, 0, 0, 0);
    push_consumer(0);
}

// ---------------------------------------------------------------------------
// Layout and key lookup
// ---------------------------------------------------------------------------
bool usb_set_layout(const char* name) {
    if (!name) return false;
    if (strcasecmp(name, "us") == 0) { s_layout = USB_LAYOUT_US; return true; }
    if (strcasecmp(name, "pl") == 0) { s_layout = USB_LAYOUT_PL; return true; }
    return false;
}

const char* usb_get_layout() {
    return s_layout == USB_LAYOUT_PL ? "pl" : "us";
}

struct SymKey { char ch; uint8_t code; bool shift; };
static const SymKey kSymbols[] = {
    {'-', 0x2D, false}, {'_', 0x2D, true},
    {'=', 0x2E, false}, {'+', 0x2E, true},
    {'[', 0x2F, false}, {'{', 0x2F, true},
    {']', 0x30, false}, {'}', 0x30, true},
    {'\\', 0x31, false}, {'|', 0x31, true},
    {';', 0x33, false}, {':', 0x33, true},
    {'\'', 0x34, false}, {'"', 0x34, true},
    {'`', 0x35, false}, {'~', 0x35, true},
    {',', 0x36, false}, {'<', 0x36, true},
    {'.', 0x37, false}, {'>', 0x37, true},
    {'/', 0x38, false}, {'?', 0x38, true},
    {'!', 0x1E, true}, {'@', 0x1F, true}, {'#', 0x20, true}, {'$', 0x21, true},
    {'%', 0x22, true}, {'^', 0x23, true}, {'&', 0x24, true}, {'*', 0x25, true},
    {'(', 0x26, true}, {')', 0x27, true},
};

// US-layout scancodes for one ASCII character.
static bool ascii_to_key(uint32_t c, UsbKey* k) {
    k->code = 0;
    k->mods = 0;
    if (c >= 'a' && c <= 'z') { k->code = (uint8_t)(0x04 + (c - 'a')); return true; }
    if (c >= 'A' && c <= 'Z') { k->code = (uint8_t)(0x04 + (c - 'A')); k->mods = MOD_LSHIFT; return true; }
    if (c >= '1' && c <= '9') { k->code = (uint8_t)(0x1E + (c - '1')); return true; }
    if (c == '0') { k->code = 0x27; return true; }
    switch (c) {
        case '\n': case '\r': k->code = 0x28; return true;   // Enter
        case 0x1B:            k->code = 0x29; return true;   // Esc
        case '\b':            k->code = 0x2A; return true;   // Backspace
        case '\t':            k->code = 0x2B; return true;   // Tab
        case ' ':             k->code = 0x2C; return true;
        case 0x7F:            k->code = 0x4C; return true;   // Delete
        default: break;
    }
    for (size_t i = 0; i < sizeof(kSymbols) / sizeof(kSymbols[0]); i++) {
        if ((uint32_t)kSymbols[i].ch == c) {
            k->code = kSymbols[i].code;
            k->mods = kSymbols[i].shift ? MOD_LSHIFT : 0;
            return true;
        }
    }
    return false;
}

// Polish letters on a Polish (Programmer's) host layout: AltGr + the base letter (+ Shift for capitals).
struct PlLetter { uint32_t lower; uint32_t upper; char base; };
static const PlLetter kPolish[] = {
    {0x0105, 0x0104, 'a'},   // ą Ą
    {0x0107, 0x0106, 'c'},   // ć Ć
    {0x0119, 0x0118, 'e'},   // ę Ę
    {0x0142, 0x0141, 'l'},   // ł Ł
    {0x0144, 0x0143, 'n'},   // ń Ń
    {0x00F3, 0x00D3, 'o'},   // ó Ó
    {0x015B, 0x015A, 's'},   // ś Ś
    {0x017A, 0x0179, 'x'},   // ź Ź
    {0x017C, 0x017B, 'z'},   // ż Ż
};

static bool codepoint_to_key(uint32_t cp, UsbKey* k) {
    if (cp < 0x80) return ascii_to_key(cp, k);
    if (s_layout != USB_LAYOUT_PL) return false;
    for (size_t i = 0; i < sizeof(kPolish) / sizeof(kPolish[0]); i++) {
        bool lower = (cp == kPolish[i].lower);
        bool upper = (cp == kPolish[i].upper);
        if (!lower && !upper) continue;
        if (!ascii_to_key((uint32_t)kPolish[i].base, k)) return false;
        k->mods = (uint8_t)(MOD_ALTGR | (upper ? MOD_LSHIFT : 0));
        return true;
    }
    return false;
}

bool usb_key_from_ascii(int ch, UsbKey* out) {
    if (!out || ch < 0 || ch > 127) return false;
    return ascii_to_key((uint32_t)ch, out);
}

struct NamedKey { const char* name; uint8_t code; uint8_t mods; };
static const NamedKey kNamedKeys[] = {
    // modifiers
    {"ctrl", 0, MOD_LCTRL},   {"lctrl", 0, MOD_LCTRL},   {"rctrl", 0, MOD_RCTRL},
    {"shift", 0, MOD_LSHIFT}, {"lshift", 0, MOD_LSHIFT}, {"rshift", 0, MOD_RSHIFT},
    {"alt", 0, MOD_LALT},     {"lalt", 0, MOD_LALT},
    {"altgr", 0, MOD_ALTGR},  {"ralt", 0, MOD_ALTGR},
    {"gui", 0, MOD_LGUI},     {"lgui", 0, MOD_LGUI},     {"rgui", 0, MOD_RGUI},
    {"win", 0, MOD_LGUI},     {"cmd", 0, MOD_LGUI},
    // keys
    {"enter", 0x28, 0},   {"return", 0x28, 0},  {"esc", 0x29, 0},    {"escape", 0x29, 0},
    {"backspace", 0x2A, 0}, {"tab", 0x2B, 0},   {"space", 0x2C, 0},
    {"capslock", 0x39, 0},  {"printscreen", 0x46, 0}, {"scrolllock", 0x47, 0}, {"pause", 0x48, 0},
    {"insert", 0x49, 0},    {"home", 0x4A, 0},  {"pageup", 0x4B, 0},  {"delete", 0x4C, 0},
    {"end", 0x4D, 0},       {"pagedown", 0x4E, 0},
    {"right", 0x4F, 0},     {"left", 0x50, 0},  {"down", 0x51, 0},    {"up", 0x52, 0},
    {"numlock", 0x53, 0},   {"menu", 0x65, 0},
};

bool usb_key_from_name(const char* name, UsbKey* out) {
    if (!name || !out) return false;

    // f1..f24
    if ((name[0] == 'f' || name[0] == 'F') && name[1] >= '1' && name[1] <= '9') {
        int n = atoi(name + 1);
        bool digits_only = true;
        for (const char* p = name + 1; *p; p++) {
            if (*p < '0' || *p > '9') { digits_only = false; break; }
        }
        if (digits_only && n >= 1 && n <= 24) {
            out->code = (uint8_t)(n <= 12 ? 0x3A + (n - 1) : 0x68 + (n - 13));
            out->mods = 0;
            return true;
        }
    }

    for (size_t i = 0; i < sizeof(kNamedKeys) / sizeof(kNamedKeys[0]); i++) {
        if (strcasecmp(name, kNamedKeys[i].name) == 0) {
            out->code = kNamedKeys[i].code;
            out->mods = kNamedKeys[i].mods;
            return true;
        }
    }
    return false;
}

// ---------------------------------------------------------------------------
// Keyboard
// ---------------------------------------------------------------------------
// Decodes one UTF-8 sequence. Always consumes at least one byte; bad bytes become U+FFFD.
static size_t utf8_next(const uint8_t* s, size_t len, uint32_t* cp) {
    uint8_t c = s[0];
    if (c < 0x80) { *cp = c; return 1; }
    size_t n;
    uint32_t v;
    if ((c & 0xE0) == 0xC0)      { n = 2; v = c & 0x1F; }
    else if ((c & 0xF0) == 0xE0) { n = 3; v = c & 0x0F; }
    else if ((c & 0xF8) == 0xF0) { n = 4; v = c & 0x07; }
    else { *cp = 0xFFFD; return 1; }
    if (len < n) { *cp = 0xFFFD; return len; }
    for (size_t i = 1; i < n; i++) {
        if ((s[i] & 0xC0) != 0x80) { *cp = 0xFFFD; return i; }
        v = (v << 6) | (s[i] & 0x3F);
    }
    *cp = v;
    return n;
}

bool usb_kbd_write(const char* utf8, size_t len) {
    if (!utf8 || !can_queue()) return false;
    const uint8_t* s = (const uint8_t*)utf8;

    // Pass 1: how many typable characters? Queue all of it or nothing.
    size_t typable = 0;
    for (size_t i = 0; i < len;) {
        uint32_t cp;
        UsbKey k;
        i += utf8_next(s + i, len - i, &cp);
        if (codepoint_to_key(cp, &k)) typable++;
    }
    if (typable * 2 > queue_free()) return false;

    // Pass 2: press + release for each. Held keys/modifiers (usb.kbdPress) are merged in.
    for (size_t i = 0; i < len;) {
        uint32_t cp;
        UsbKey k;
        i += utf8_next(s + i, len - i, &cp);
        if (!codepoint_to_key(cp, &k)) continue;   // characters this layout can't type are skipped
        push_kbd(k.mods, k.code);
        push_kbd(0, 0);
    }
    return true;
}

bool usb_kbd_press(const UsbKey& key) {
    if (!can_queue() || queue_free() < 1) return false;
    if (key.code) {
        bool present = false;
        int free_slot = -1;
        for (int i = 0; i < 6; i++) {
            if (s_keys[i] == key.code) present = true;
            else if (s_keys[i] == 0 && free_slot < 0) free_slot = i;
        }
        if (!present) {
            if (free_slot < 0) return false;   // 6 keys already held (HID limit)
            s_keys[free_slot] = key.code;
        }
    }
    s_mods |= key.mods;
    return push_kbd(0, 0);
}

bool usb_kbd_release(const UsbKey& key) {
    if (!can_queue() || queue_free() < 1) return false;
    if (key.code) {
        for (int i = 0; i < 6; i++) {
            if (s_keys[i] == key.code) s_keys[i] = 0;
        }
    }
    s_mods &= (uint8_t)~key.mods;
    return push_kbd(0, 0);
}

bool usb_kbd_tap(const UsbKey& key) {
    if (!can_queue() || queue_free() < 2) return false;
    push_kbd(key.mods, key.code);
    push_kbd(0, 0);
    return true;
}

void usb_kbd_release_all() {
    s_mods = 0;
    memset(s_keys, 0, sizeof(s_keys));
    if (can_queue() && queue_free() >= 1) push_kbd(0, 0);
}

uint32_t usb_kbd_pending() {
    return s_count;
}

uint8_t usb_kbd_leds() {
    return s_leds;
}

// ---------------------------------------------------------------------------
// Consumer control
// ---------------------------------------------------------------------------
struct NamedUsage { const char* name; uint16_t usage; };
static const NamedUsage kConsumer[] = {
    {"play", 0x00CD},       {"playpause", 0x00CD},
    {"next", 0x00B5},       {"prev", 0x00B6},      {"previous", 0x00B6},
    {"stop", 0x00B7},       {"eject", 0x00B8},
    {"mute", 0x00E2},       {"volup", 0x00E9},     {"voldown", 0x00EA},
    {"brightup", 0x006F},   {"brightdown", 0x0070},
    {"home", 0x0223},       {"back", 0x0224},      {"search", 0x0221},
    {"calculator", 0x0192}, {"mail", 0x018A},      {"browser", 0x0196},
};

uint16_t usb_consumer_from_name(const char* name) {
    if (!name) return 0;
    for (size_t i = 0; i < sizeof(kConsumer) / sizeof(kConsumer[0]); i++) {
        if (strcasecmp(name, kConsumer[i].name) == 0) return kConsumer[i].usage;
    }
    return 0;
}

bool usb_consumer_tap(uint16_t usage) {
    if (!can_queue() || queue_free() < 2) return false;
    push_consumer(usage);
    push_consumer(0);
    return true;
}

// ---------------------------------------------------------------------------
// Mouse
// ---------------------------------------------------------------------------
uint8_t usb_mouse_button_from_name(const char* name) {
    if (!name) return 0;
    if (strcasecmp(name, "left") == 0)    return 0x01;
    if (strcasecmp(name, "right") == 0)   return 0x02;
    if (strcasecmp(name, "middle") == 0)  return 0x04;
    if (strcasecmp(name, "back") == 0)    return 0x08;
    if (strcasecmp(name, "forward") == 0) return 0x10;
    return 0;
}

static int8_t clamp_axis(int v) {
    if (v > 127) return 127;
    if (v < -127) return -127;
    return (int8_t)v;
}

bool usb_mouse_move(int dx, int dy, int wheel) {
    if (!can_queue() || queue_free() < 1) return false;
    return push_mouse(s_buttons, clamp_axis(dx), clamp_axis(dy), clamp_axis(wheel));
}

bool usb_mouse_press(uint8_t buttons) {
    if (!can_queue() || queue_free() < 1) return false;
    s_buttons |= (uint8_t)(buttons & 0x1F);
    return push_mouse(s_buttons, 0, 0, 0);
}

bool usb_mouse_release(uint8_t buttons) {
    if (!can_queue() || queue_free() < 1) return false;
    s_buttons &= (uint8_t)~buttons;
    return push_mouse(s_buttons, 0, 0, 0);
}

bool usb_mouse_click(uint8_t buttons) {
    if (!can_queue() || queue_free() < 2) return false;
    push_mouse((uint8_t)(s_buttons | (buttons & 0x1F)), 0, 0, 0);
    push_mouse(s_buttons, 0, 0, 0);
    return true;
}

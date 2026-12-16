#pragma once

#include <cstddef>
#include <cstdint>

// USB HID device for Lua apps: keyboard + mouse + consumer control as ONE composite HID interface.
//
// How it fits together
//  - Nothing USB-related runs at boot. usb_service_begin() starts HID the first time an app calls
//    usb.begin(), exactly like msc_mode.cpp calls USB.begin() lazily. That call switches the S3's
//    D-/D+ pins (G19/G20) from the USB-Serial/JTAG block (HWCDC, the normal `Serial`) to the
//    USB-OTG block (TinyUSB). The PC sees the device re-enumerate and the serial console goes
//    away until the next reboot (same as leaving MSC mode).
//  - Lua never talks to the USB stack directly. Every call just queues HID reports and returns, and
//    usb_service_update() (called from loop() in main.cpp) sends them as fast as the host polls.
//    That keeps typing from blocking apps or tripping the script watchdog. It also reattaches the
//    TinyUSB device after a cable disconnect so the host can enumerate it again without a reboot.
//  - When an app closes (lua_core_reset_app) the queue is dropped and an all-released report is
//    sent for the keyboard, mouse and consumer control, so a key can never stay held down.

enum UsbLayout : uint8_t {
    USB_LAYOUT_US = 0,   // US keyboard layout on the host (also right for Polish Programmer's for ASCII)
    USB_LAYOUT_PL = 1,   // Polish (Programmer's) on the host: adds ą ć ę ł ń ó ś ź ż via AltGr
};

// One physical key: a HID usage code and/or modifier bits (HID modifier byte layout:
// 0x01 LCtrl, 0x02 LShift, 0x04 LAlt, 0x08 LGui, 0x10 RCtrl, 0x20 RShift, 0x40 RAlt/AltGr, 0x80 RGui).
// A pure modifier key (ctrl, shift...) has code == 0.
struct UsbKey {
    uint8_t code;
    uint8_t mods;
};

// ---- lifecycle ----
bool usb_service_begin();        // start HID (re-enumerates). Safe to call again. false on out-of-memory
bool usb_service_started();      // usb_service_begin() has been called since boot
bool usb_service_connected();    // started, enumerated by a host, and not suspended
void usb_service_update();       // main-loop pump: sends queued reports. Cheap when idle
void usb_service_reset_app();    // app closed: drop the queue and release everything

// ---- layout (affects usb_kbd_write only) ----
bool usb_set_layout(const char* name);   // "us" | "pl" (case-insensitive). false if unknown
const char* usb_get_layout();

// ---- key lookup ----
bool usb_key_from_ascii(int ch, UsbKey* out);          // the integer on_key() gives you
bool usb_key_from_name(const char* name, UsbKey* out); // "enter", "f5", "ctrl", "pagedown"...

// ---- keyboard (all return false, queueing nothing, if not connected or the queue is full) ----
bool usb_kbd_write(const char* utf8, size_t len);      // type text (UTF-8, \n = Enter, \t = Tab)
bool usb_kbd_press(const UsbKey& key);                 // hold
bool usb_kbd_release(const UsbKey& key);
bool usb_kbd_tap(const UsbKey& key);                   // press + release
void usb_kbd_release_all();
uint32_t usb_kbd_pending();                            // reports still queued; 0 = everything sent
uint8_t usb_kbd_leds();                                // host LED state: bit0 Num, bit1 Caps, bit2 Scroll

// ---- consumer control (volume, media keys...) ----
uint16_t usb_consumer_from_name(const char* name);     // 0 if unknown
bool usb_consumer_tap(uint16_t usage);

// ---- mouse ----
uint8_t usb_mouse_button_from_name(const char* name);  // bit mask, 0 if unknown
bool usb_mouse_move(int dx, int dy, int wheel);        // each clamped to -127..127 per call
bool usb_mouse_press(uint8_t buttons);                 // bit0 left, bit1 right, bit2 middle, bit3 back, bit4 forward
bool usb_mouse_release(uint8_t buttons);
bool usb_mouse_click(uint8_t buttons);

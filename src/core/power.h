#pragma once
#include <cstdint>

// Sleep (light sleep): screen off, CPU stopped, everything in RAM kept. The device resumes exactly
// where it was (the running app, its Lua state and the menu position are untouched).
//
//  * Auto-sleep: after SLEEP_TIMEOUT_MIN minutes without a key press (config.lua `sleep_minutes`,
//    0 = never). Any key wakes it.
//  * Lua: sys.sleep([wake]) asks for sleep; see SleepWake for the wake-up key choices.
//
// The key that wakes the device is swallowed - it is never delivered to the app, so waking up with
// Enter (or ESC) does not also press Enter (or close the app).

enum SleepWake : uint8_t {
    SLEEP_WAKE_ANY = 0,   // any key press wakes the device
    SLEEP_WAKE_TICK,      // only the ` key (ESC without Fn)
    SLEEP_WAKE_ESC,       // only Fn + ` (ESC with Fn)
};

void power_init();                        // call once at boot, after config_load()
void power_note_activity();               // a key was pressed: restart the idle timer
void power_tick();                        // call every loop(): runs a requested sleep + auto-sleep

// Per-app override of the idle timeout, in minutes (0 = never sleep while this app runs).
// Cleared automatically when the app closes. Without an override an open app uses
// APP_SLEEP_TIMEOUT_MIN and the menu uses SLEEP_TIMEOUT_MIN.
void power_set_app_timeout(uint32_t minutes);
void power_clear_app_timeout();
uint32_t power_effective_timeout_min();   // the timeout in force right now

// Queue a sleep. It starts after the current script call (update/on_key) has returned, so it is safe
// to call from Lua. Execution continues at the next frame after waking up.
void power_request_sleep(SleepWake wake);

// Sleep right now, blocking until the wake key is pressed.
void power_sleep_now(SleepWake wake);

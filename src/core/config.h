#pragma once
#include <cstdint>

// Runtime-configurable firmware settings, loaded from
// /singularity/system/config.lua at boot, saved back on change.

extern uint16_t THEME_COLOR;
extern uint32_t BOOT_DELAY_MS;
extern uint8_t VOLUME_LEVEL;   // global volume step; owned by sound_service, saved via config_save()
extern uint32_t SLEEP_TIMEOUT_MIN; // auto-sleep after this many idle minutes in the menu; 0 = never (default 5)
extern uint32_t APP_SLEEP_TIMEOUT_MIN; // same, but while an app is open; 0 = never (default 30)

#define SG_SLEEP_MINUTES_MAX 1440  // 24 h, anything above is clamped

void config_load();
void config_save();
void config_set_theme_color(uint16_t color);
void config_set_boot_delay_ms(uint32_t ms);
void config_set_sleep_minutes(uint32_t minutes); // 0 disables auto-sleep, clamped to SG_SLEEP_MINUTES_MAX, saves
void config_set_app_sleep_minutes(uint32_t minutes); // same, for while an app is open
void config_set_timezone(const char* tz); // POSIX TZ string, applies immediately and saves
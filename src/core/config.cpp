#include "config.h"
#include <cstring>
#include "paths.h"
#include "lua_core.h"
#include "../modules/storage/storage_service.h"
#include "../modules/ntp/ntp_service.h"
#include "../modules/sound/sound_service.h"

#define SG_BOOT_DELAY_MIN 1000  //1s min
#define SG_BOOT_DELAY_MAX 10000 //10s max
#define SG_TIMEZONE_MAX_LEN 47

uint16_t THEME_COLOR = 0x07E0;   // default green (565 format), used if no config exists
uint32_t BOOT_DELAY_MS = 3000;
uint8_t VOLUME_LEVEL = 5;        // global volume step 0..SG_VOLUME_MAX_LEVEL (0 = mute)
uint32_t SLEEP_TIMEOUT_MIN = 5;  // idle minutes before auto-sleep, 0 = disabled
uint32_t APP_SLEEP_TIMEOUT_MIN = 30; // same while an app is open, 0 = disabled
static std::string g_timezone = "UTC0";   // POSIX TZ string

static uint32_t clamp_boot_delay(uint32_t value) {
    if (value < SG_BOOT_DELAY_MIN) return SG_BOOT_DELAY_MIN;
    if (value > SG_BOOT_DELAY_MAX) return SG_BOOT_DELAY_MAX;
    return value;
}

void config_load() {
    char buf[512];
    if (!storage_read(SG_SYSTEM_DIR "/config.lua", buf, sizeof(buf))) {
        return; // no config yet — keep defaults, don't error
    }

    LuaConfig cfg = lua_core_load_config(buf);

    if (cfg.has_theme_color) THEME_COLOR = cfg.theme_color;
    if (cfg.has_boot_delay_ms) BOOT_DELAY_MS = clamp_boot_delay(cfg.boot_delay_ms);
    if (cfg.has_volume) {
        VOLUME_LEVEL = (uint8_t)(cfg.volume > SG_VOLUME_MAX_LEVEL ? SG_VOLUME_MAX_LEVEL : cfg.volume);
    }
    if (cfg.has_sleep_minutes) {
        SLEEP_TIMEOUT_MIN = cfg.sleep_minutes > SG_SLEEP_MINUTES_MAX ? SG_SLEEP_MINUTES_MAX : cfg.sleep_minutes;
    }
    if (cfg.has_app_sleep_minutes) {
        APP_SLEEP_TIMEOUT_MIN = cfg.app_sleep_minutes > SG_SLEEP_MINUTES_MAX ? SG_SLEEP_MINUTES_MAX : cfg.app_sleep_minutes;
    }
    if (cfg.has_timezone && !cfg.timezone.empty() && cfg.timezone.size() <= SG_TIMEZONE_MAX_LEN) {
        g_timezone = cfg.timezone;
        ntp_set_timezone(g_timezone.c_str());
    }
}

void config_save() {
    std::string out = "return {\n";
    out += "    theme_color = " + std::to_string(THEME_COLOR) + ",\n";
    out += "    boot_delay_ms = " + std::to_string(BOOT_DELAY_MS) + ",\n";
    out += "    volume = " + std::to_string(VOLUME_LEVEL) + ",\n";
    out += "    sleep_minutes = " + std::to_string(SLEEP_TIMEOUT_MIN) + ",\n";
    out += "    app_sleep_minutes = " + std::to_string(APP_SLEEP_TIMEOUT_MIN) + ",\n";
    out += "    timezone = \"" + storage_escape_lua_string(g_timezone) + "\",\n";
    out += "}\n";
    storage_write(SG_SYSTEM_DIR "/config.lua", out.c_str());
}

void config_set_theme_color(uint16_t color) {
    THEME_COLOR = color;
    config_save();
}

void config_set_boot_delay_ms(uint32_t ms) {
    BOOT_DELAY_MS = clamp_boot_delay(ms);
    config_save();
}

void config_set_sleep_minutes(uint32_t minutes) {
    SLEEP_TIMEOUT_MIN = minutes > SG_SLEEP_MINUTES_MAX ? SG_SLEEP_MINUTES_MAX : minutes;
    config_save();
}

void config_set_app_sleep_minutes(uint32_t minutes) {
    APP_SLEEP_TIMEOUT_MIN = minutes > SG_SLEEP_MINUTES_MAX ? SG_SLEEP_MINUTES_MAX : minutes;
    config_save();
}

void config_set_timezone(const char* tz) {
    if (!tz || !*tz || strlen(tz) > SG_TIMEZONE_MAX_LEN) return;
    g_timezone = tz;
    ntp_set_timezone(g_timezone.c_str());
    config_save();
}
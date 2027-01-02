#include "lua_bindings.h"
#include "lua_core.h"
#include "status_bar.h"
#include "config.h"
#include "pins.h"
#include "power.h"
#include "../modules/ir/ir_service.h"
#include "M5Cardputer.h"
#include "../modules/wifi/wifi.h"
#include "../modules/ble/ble_service.h"
#include "../modules/espnow/espnow_service.h"
#include "../modules/ui/ui_list.h"
#include "../modules/ui/ui_text_input.h"
#include "../modules/ui/ui_file_browser.h"
#include "../modules/http/http_service.h"
#include "../modules/i2c/i2c_service.h"
#include "../modules/sound/sound_service.h"
#include "../modules/ntp/ntp_service.h"
#include "../modules/nfc/nfc_service.h"
#include "../modules/rf/rf_service.h"

extern "C" {
    #include "lua.h"
    #include "lauxlib.h"
}

#include <ArduinoJson.h>
#include <esp_now.h>
#include <freertos/FreeRTOS.h>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

//default draw color
static uint16_t g_draw_color = 0xFFFF;
static M5Canvas g_lua_framebuffer(&M5Cardputer.Display);
static bool g_lua_framebuffer_enabled = false;
static bool g_lua_framebuffer_created = false;

template<typename F>
static void lua_gfx_target(F&& fn) {
    if (g_lua_framebuffer_enabled) {
        fn(g_lua_framebuffer);
    } else {
        fn(M5Cardputer.Display);
    }
}

static int l_gfx_set_framebuffer(lua_State* L) {
    g_lua_framebuffer_enabled = lua_toboolean(L, 1);
    if (g_lua_framebuffer_enabled) {
        if (!g_lua_framebuffer_created) {
            g_lua_framebuffer.setColorDepth(16);
            g_lua_framebuffer.createSprite(M5Cardputer.Display.width(),
                                           M5Cardputer.Display.height());
            g_lua_framebuffer_created = true;
        }
        g_lua_framebuffer.fillSprite(BLACK);
    }
    lua_pushboolean(L, g_lua_framebuffer_enabled);
    return 1;
}

void lua_gfx_frame_begin() {
}

void lua_gfx_frame_end() {
    if (!g_lua_framebuffer_enabled || !g_lua_framebuffer_created) return;
    g_lua_framebuffer.pushSprite(0, 0);
    M5Cardputer.Display.waitDMA();
}

void lua_gfx_frame_reset() {
    if (g_lua_framebuffer_created) {
        M5Cardputer.Display.waitDMA();
        g_lua_framebuffer.deleteSprite();
        g_lua_framebuffer_created = false;
    }
    g_lua_framebuffer_enabled = false;
}

// Hardware bindings

static int l_config_set_theme_color(lua_State* L) {
    int color = luaL_checkinteger(L, 1);
    config_set_theme_color((uint16_t)color);
    return 0;
}

static int l_config_set_boot_delay(lua_State* L) {
    int ms = luaL_checkinteger(L, 1);
    config_set_boot_delay_ms((uint32_t)ms);
    return 0;
}

// cnfig.setSleepTimeout(minutes) - idle minutes before auto-sleep, 0 disables it. Persists to config.lua.
static int l_config_set_sleep_timeout(lua_State* L) {
    lua_Integer minutes = luaL_checkinteger(L, 1);
    if (minutes < 0) minutes = 0;
    if (minutes > SG_SLEEP_MINUTES_MAX) minutes = SG_SLEEP_MINUTES_MAX;
    config_set_sleep_minutes((uint32_t)minutes);
    return 0;
}

// cnfig.getSleepTimeout() -> minutes (0 = auto-sleep is off)
static int l_config_get_sleep_timeout(lua_State* L) {
    lua_pushinteger(L, (lua_Integer)SLEEP_TIMEOUT_MIN);
    return 1;
}

// cnfig.setAppSleepTimeout(minutes) - idle minutes before auto-sleep while an app is open, 0 = never
static int l_config_set_app_sleep_timeout(lua_State* L) {
    lua_Integer minutes = luaL_checkinteger(L, 1);
    if (minutes < 0) minutes = 0;
    if (minutes > SG_SLEEP_MINUTES_MAX) minutes = SG_SLEEP_MINUTES_MAX;
    config_set_app_sleep_minutes((uint32_t)minutes);
    return 0;
}

static int l_config_get_app_sleep_timeout(lua_State* L) {
    lua_pushinteger(L, (lua_Integer)APP_SLEEP_TIMEOUT_MIN);
    return 1;
}

// cnfig.setTimezone("CET-1CEST,M3.5.0,M10.5.0/3") - POSIX TZ string, persists to config.lua
static int l_config_set_timezone(lua_State* L) {
    const char* tz = luaL_checkstring(L, 1);
    size_t len = strlen(tz);
    if (len == 0 || len > 47) {
        return luaL_argerror(L, 1, "timezone must be a POSIX TZ string of 1..47 characters");
    }
    config_set_timezone(tz);
    return 0;
}

static int l_gpio_write(lua_State* L) {
    int pin = luaL_checkinteger(L, 1);
    int value = luaL_checkinteger(L, 2);

    if (!pin_is_valid(pin)) {
        return luaL_error(L, "GPIO %d does not exist on this chip", pin);
    }
    if (pin_is_reserved(pin)) {
        return luaL_error(L, "GPIO %d is reserved by the firmware", pin);
    }
    if (i2c_is_active() && (pin == SG_PIN_GROVE_SDA || pin == SG_PIN_GROVE_SCL)) {
        return luaL_error(L, "GPIO %d is in use by I2C (call i2c.close() first)", pin);
    }

    pinMode(pin, OUTPUT);
    digitalWrite(pin, value != 0 ? HIGH : LOW);
    return 0;
}

static int l_gpio_read(lua_State* L) {
    int pin = luaL_checkinteger(L, 1);

    if (!pin_is_valid(pin)) {
        return luaL_error(L, "GPIO %d does not exist on this chip", pin);
    }
    if (pin_is_reserved(pin)) {
        return luaL_error(L, "GPIO %d is reserved by the firmware", pin);
    }
    if (i2c_is_active() && (pin == SG_PIN_GROVE_SDA || pin == SG_PIN_GROVE_SCL)) {
        return luaL_error(L, "GPIO %d is in use by I2C (call i2c.close() first)", pin);
    }

    pinMode(pin, INPUT);
    lua_pushinteger(L, digitalRead(pin));
    return 1;
}

// Returns true if the protocol is supported and the signal was sent, false otherwise.
static int l_ir_send_protocol(lua_State* L) {
    const char* protocol = luaL_checkstring(L, 1);
    uint32_t address = (uint32_t)luaL_checkinteger(L, 2);
    uint32_t command = (uint32_t)luaL_checkinteger(L, 3);
    lua_pushboolean(L, ir_send_protocol(protocol, address, command));
    return 1;
}

static int l_ir_send_raw(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    // Accept kHz (38) or Hz (38000), and floats like 38.0 (freq / 1000 gives a float in Lua).
    // Integer math only: the xtensa GCC 8.4 toolchain crashes (ICE) on the float clamping.
    lua_Integer freq = (lua_Integer)luaL_checknumber(L, 2);
    if (freq >= 1000) freq /= 1000;
    if (freq < 1 || freq > 255) {
        return luaL_error(L, "carrier frequency must be 1..255 kHz (or 1000..255000 Hz)");
    }

    int len = (int)lua_rawlen(L, 1);
    if (len < 1) return luaL_error(L, "raw IR data is empty");
    if (len > 4096) return luaL_error(L, "raw IR data is limited to 4096 timings");

    uint16_t* data = (uint16_t*)malloc(len * sizeof(uint16_t));
    if (!data) return luaL_error(L, "out of memory for raw IR data");

    for (int i = 0; i < len; i++) {
        lua_rawgeti(L, 1, i + 1); // Lua arrays are 1-indexed
        lua_Integer t = lua_tointeger(L, -1);
        lua_pop(L, 1);
        if (t < 0) t = 0;
        if (t > 65535) t = 65535;
        data[i] = (uint16_t)t;
    }

    ir_send_raw(data, len, (uint16_t)freq);
    free(data);

    return 0;
}

static int l_ir_receive_available(lua_State* L) {
    lua_pushboolean(L, ir_receive_available());
    return 1;
}

static int l_ir_receive_get_result(lua_State* L) {
    lua_pushstring(L, ir_receive_get_result().c_str());
    return 1;
}

static int l_ir_receive_resume(lua_State* L) {
    ir_receive_resume();
    return 0;
}

static int l_ir_receive_get_address(lua_State* L) {
    lua_pushinteger(L, ir_receive_get_address());
    return 1;
}

static int l_ir_receive_get_command(lua_State* L) {
    lua_pushinteger(L, ir_receive_get_command());
    return 1;
}

static int l_ir_receive_get_protocol(lua_State* L) {
    lua_pushstring(L, ir_receive_get_protocol().c_str());
    return 1;
}

static int l_serial_print(lua_State* L) {
    const char* str = luaL_checkstring(L, 1);
    Serial.print(str);
    return 0;
}

static int l_millis(lua_State* L) {
    lua_pushinteger(L, (lua_Integer)millis());
    return 1;
}

static int l_key_is_pressed(lua_State* L) {
    int key = luaL_checkinteger(L, 1);
    lua_pushboolean(L, M5Cardputer.Keyboard.isKeyPressed((char)key));
    return 1;
}

static int l_get_imu(lua_State* L) {

    M5.Imu.update();

    float ax = 0.0f, ay = 0.0f, az = 0.0f;
    float gx = 0.0f, gy = 0.0f, gz = 0.0f;

    M5.Imu.getAccel(&ax, &ay, &az);
    M5.Imu.getGyro(&gx, &gy, &gz);

    lua_createtable(L, 6, 0);

    float values[6] = { ax, ay, az, gx, gy, gz };

    for (int i = 0; i < 6; i++) {
        lua_pushnumber(L, values[i]);
        lua_rawseti(L, -2, i + 1);
    }

    return 1;
}

// sys.sleep([wake]) - turn the screen off and sleep until the wake key is pressed.
//   wake = "any" (default): any key wakes it
//          "`":   only the ` key (ESC without Fn)
//          "esc": only Fn + ` (ESC with Fn)
// The sleep starts after the current update()/on_key()/top-level code returns, and the app carries
// on where it was after waking up. The wake key is not passed on to the app.
static int l_sys_sleep(lua_State* L) {
    const char* wake = luaL_optstring(L, 1, "any");
    SleepWake mode;
    if (strcmp(wake, "any") == 0) {
        mode = SLEEP_WAKE_ANY;
    } else if (strcmp(wake, "`") == 0) {
        mode = SLEEP_WAKE_TICK;
    } else if (strcmp(wake, "esc") == 0) {
        mode = SLEEP_WAKE_ESC;
    } else {
        return luaL_argerror(L, 1, "wake must be \"any\", \"`\" or \"esc\"");
    }
    power_request_sleep(mode);
    return 0;
}

// sys.setSleepTimeout([minutes]) - override the idle auto-sleep timeout for this app run only.
//   minutes = 0: never auto-sleep while this app runs; nil/omitted: back to the configured value.
// sys.getSleepTimeout() -> the timeout in force right now (minutes, 0 = never)
static int l_sys_set_sleep_timeout(lua_State* L) {
    if (lua_isnoneornil(L, 1)) {
        power_clear_app_timeout();
        return 0;
    }
    lua_Integer minutes = luaL_checkinteger(L, 1);
    if (minutes < 0) minutes = 0;
    power_set_app_timeout((uint32_t)minutes);
    return 0;
}

static int l_sys_get_sleep_timeout(lua_State* L) {
    lua_pushinteger(L, (lua_Integer)power_effective_timeout_min());
    return 1;
}

// sys.appDir() -> "/singularity/apps/<...>/<app>" (no trailing slash), nil for built-in apps
static int l_sys_app_dir(lua_State* L) {
    const char* dir = lua_core_get_app_dir();
    if (dir && *dir) lua_pushstring(L, dir);
    else lua_pushnil(L);
    return 1;
}

// NTP is owned by the firmware (see ntp_service.h); apps only read the time.
static int l_sys_ntp_synced(lua_State* L) {
    lua_pushboolean(L, ntp_synced());
    return 1;
}

// sys.epoch() -> seconds since 1970 (UTC), nil if the clock was never set
static int l_sys_epoch(lua_State* L) {
    if (!ntp_time_valid()) {
        lua_pushnil(L);
        return 1;
    }
    lua_pushinteger(L, (lua_Integer)time(nullptr));
    return 1;
}

static void set_int_field(lua_State* L, const char* key, int value) {
    lua_pushinteger(L, value);
    lua_setfield(L, -2, key);
}

// sys.time() -> {year, month, day, hour, min, sec, wday, yday} in the timezone set with
// cnfig.setTimezone (UTC by default); wday 1 = Sunday (same as Lua's os.date "*t"). nil if never set.
static int l_sys_time(lua_State* L) {
    struct tm t;
    if (!ntp_get_local_time(&t)) {
        lua_pushnil(L);
        return 1;
    }

    lua_createtable(L, 0, 8);
    set_int_field(L, "year", t.tm_year + 1900);
    set_int_field(L, "month", t.tm_mon + 1);
    set_int_field(L, "day", t.tm_mday);
    set_int_field(L, "hour", t.tm_hour);
    set_int_field(L, "min", t.tm_min);
    set_int_field(L, "sec", t.tm_sec);
    set_int_field(L, "wday", t.tm_wday + 1);
    set_int_field(L, "yday", t.tm_yday + 1);
    return 1;
}

    


// -----Wifi Bindings-------
static int l_wifi_connect(lua_State* L) {
    const char* ssid = luaL_checkstring(L, 1);
    const char* pass = luaL_checkstring(L, 2);
    bool ok = wifi_connect(ssid, pass);
    lua_core_watchdog_kick(); // time spent blocking on the network doesn't count against the script
    lua_pushboolean(L, ok);
    return 1;
}

static int l_wifi_is_connected(lua_State* L) {
    lua_pushboolean(L, wifi_is_connected());
    return 1;
}

static int l_wifi_get_ip(lua_State* L) {
    lua_pushstring(L, wifi_get_ip());
    return 1;
}

static int l_wifi_disconnect(lua_State* L) {
    wifi_disconnect();
    return 0;
}

static int l_wifi_get_rssi(lua_State* L) {
    lua_pushinteger(L, wifi_get_rssi());
    return 1;
}

static int l_wifi_add_network(lua_State* L) {
    const char* ssid = luaL_checkstring(L, 1);
    const char* pass = luaL_checkstring(L, 2);
    wifi_add_network(ssid, pass);
    return 0;
}

static int l_wifi_set_autoconnect(lua_State* L) {
    bool enabled = lua_toboolean(L, 1);
    wifi_set_autoconnect(enabled);
    return 0;
}

static int l_wifi_get_autoconnect(lua_State* L) {
    lua_pushboolean(L, wifi_get_autoconnect());
    return 1;
}

static int l_wifi_get_ssid(lua_State* L) {
    lua_pushstring(L, wifi_get_ssid());
    return 1;
}

static int l_wifi_remove_network(lua_State* L) {
    int index = luaL_checkinteger(L, 1);
    wifi_remove_network(index);
    return 0;
}

static int l_wifi_get_network_count(lua_State* L) {
    lua_pushinteger(L, wifi_get_network_count());
    return 1;
}

static int l_wifi_get_network_ssid(lua_State* L) {
    int index = luaL_checkinteger(L, 1);
    lua_pushstring(L, wifi_get_network_ssid(index));
    return 1;
}

static int l_wifi_scan_start(lua_State* L) {
    bool show_hidden = lua_toboolean(L, 1);
    lua_pushboolean(L, wifi_scan_start(show_hidden));
    return 1;
}

static int l_wifi_scan_status(lua_State* L) {
    lua_pushstring(L, wifi_scan_status());
    return 1;
}

static int l_wifi_scan_count(lua_State* L) {
    lua_pushinteger(L, wifi_scan_get_count());
    return 1;
}

static int l_wifi_scan_get(lua_State* L) {
    int index = luaL_checkinteger(L, 1);
    WifiScanResult result;
    if (!wifi_scan_get_result(index, result)) {
        lua_pushnil(L);
        return 1;
    }

    lua_createtable(L, 0, 5);
    lua_pushstring(L, result.ssid.c_str());
    lua_setfield(L, -2, "ssid");
    lua_pushstring(L, result.bssid.c_str());
    lua_setfield(L, -2, "bssid");
    lua_pushinteger(L, result.rssi);
    lua_setfield(L, -2, "rssi");
    lua_pushinteger(L, result.channel);
    lua_setfield(L, -2, "channel");
    lua_pushinteger(L, result.encryption);
    lua_setfield(L, -2, "encryption");
    return 1;
}


static void push_byte_table(lua_State* L, const uint8_t* data, size_t length) {
    lua_createtable(L, (int)length, 0);
    for (size_t i = 0; i < length; i++) {
        lua_pushinteger(L, data[i]);
        lua_rawseti(L, -2, (int)i + 1);
    }
}

static void push_string_byte_table(lua_State* L, const std::string& value) {
    push_byte_table(L, (const uint8_t*)value.data(), value.size());
}

static void push_string_array(lua_State* L, const std::vector<std::string>& values) {
    lua_createtable(L, (int)values.size(), 0);
    for (size_t i = 0; i < values.size(); i++) {
        lua_pushstring(L, values[i].c_str());
        lua_rawseti(L, -2, (int)i + 1);
    }
}

static int l_ble_scan_start(lua_State* L) {
    uint32_t duration = (uint32_t)luaL_optinteger(L, 1, 5);
    bool active = lua_isnoneornil(L, 2) ? true : lua_toboolean(L, 2);
    if (duration == 0) duration = 1;
    lua_pushboolean(L, ble_scan_start(duration, active));
    return 1;
}

static int l_ble_scan_status(lua_State* L) {
    lua_pushstring(L, ble_scan_status());
    return 1;
}

static int l_ble_scan_count(lua_State* L) {
    lua_pushinteger(L, ble_scan_get_count());
    return 1;
}

static int l_ble_scan_get(lua_State* L) {
    int index = luaL_checkinteger(L, 1);
    BleScanResult result;
    if (!ble_scan_get_result(index, result)) {
        lua_pushnil(L);
        return 1;
    }

    lua_createtable(L, 0, 13);
    lua_pushstring(L, result.address.c_str());
    lua_setfield(L, -2, "address");
    lua_pushinteger(L, result.address_type);
    lua_setfield(L, -2, "address_type");
    lua_pushinteger(L, result.rssi);
    lua_setfield(L, -2, "rssi");
    lua_pushstring(L, result.name.c_str());
    lua_setfield(L, -2, "name");
    if (result.has_appearance) {
        lua_pushinteger(L, result.appearance);
        lua_setfield(L, -2, "appearance");
    }
    if (result.has_tx_power) {
        lua_pushinteger(L, result.tx_power);
        lua_setfield(L, -2, "tx_power");
    }
    push_string_array(L, result.service_uuids);
    lua_setfield(L, -2, "service_uuids");
    push_string_array(L, result.service_data_uuids);
    lua_setfield(L, -2, "service_data_uuids");
    lua_createtable(L, (int)result.service_data.size(), 0);
    for (size_t i = 0; i < result.service_data.size(); i++) {
        push_string_byte_table(L, result.service_data[i]);
        lua_rawseti(L, -2, (int)i + 1);
    }
    lua_setfield(L, -2, "service_data");
    push_string_byte_table(L, result.manufacturer_data);
    lua_setfield(L, -2, "manufacturer_data");
    push_byte_table(L, result.payload.data(), result.payload.size());
    lua_setfield(L, -2, "payload");
    return 1;
}

static int l_ble_parse_advertisement(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    size_t length = lua_rawlen(L, 1);
    if (length > 255) return luaL_error(L, "advertisement payload is limited to 255 bytes");

    // Fixed stack buffer (max 255 bytes): luaL_error/luaL_checkinteger longjmp
    // and would skip a std::vector destructor, leaking its heap block.
    uint8_t data[255];
    for (size_t i = 0; i < length; i++) {
        lua_rawgeti(L, 1, (int)i + 1);
        lua_Integer byte = luaL_checkinteger(L, -1);
        lua_pop(L, 1);
        if (byte < 0 || byte > 255) return luaL_error(L, "advertisement bytes must be in range 0..255");
        data[i] = (uint8_t)byte;
    }

    std::vector<BleAdField> fields = ble_parse_advertisement(data, length);
    lua_createtable(L, (int)fields.size(), 0);
    for (size_t i = 0; i < fields.size(); i++) {
        const BleAdField& field = fields[i];
        lua_createtable(L, 0, 8);
        lua_pushinteger(L, field.type);
        lua_setfield(L, -2, "type");
        lua_pushinteger(L, (lua_Integer)field.data.size() + 1);
        lua_setfield(L, -2, "length");
        push_byte_table(L, field.data.data(), field.data.size());
        lua_setfield(L, -2, "data");
        if (!field.name.empty()) {
            lua_pushstring(L, field.name.c_str());
            lua_setfield(L, -2, "name");
        }
        if (!field.uuid.empty()) {
            lua_pushstring(L, field.uuid.c_str());
            lua_setfield(L, -2, "uuid");
        }
        if (field.has_flags) {
            lua_pushinteger(L, field.flags);
            lua_setfield(L, -2, "flags");
        }
        if (field.has_tx_power) {
            lua_pushinteger(L, field.tx_power);
            lua_setfield(L, -2, "tx_power");
        }
        if (field.has_company_id) {
            lua_pushinteger(L, field.company_id);
            lua_setfield(L, -2, "company_id");
        }
        lua_rawseti(L, -2, (int)i + 1);
    }
    return 1;
}

// -----I2C Bindings (Grove port)-------
// Fixed stack buffers on purpose: luaL_error longjmps and would skip C++ destructors.

static uint8_t i2c_check_addr(lua_State* L, int idx) {
    lua_Integer a = luaL_checkinteger(L, idx);
    if (a < 0x08 || a > 0x77) {
        luaL_argerror(L, idx, "I2C address must be 0x08..0x77");
    }
    return (uint8_t)a;
}

static void i2c_check_active(lua_State* L) {
    if (!i2c_is_active()) luaL_error(L, "I2C not started: call i2c.begin() first");
}

// Accepts a Lua string (raw bytes) or an array of integers 0..255.
static size_t i2c_arg_bytes(lua_State* L, int idx, uint8_t* buf, size_t max) {
    size_t len = 0;
    if (lua_type(L, idx) == LUA_TSTRING) {
        const char* s = lua_tolstring(L, idx, &len);
        if (len > max) luaL_argerror(L, idx, "too many bytes (max 255)");
        std::memcpy(buf, s, len);
        return len;
    }
    luaL_checktype(L, idx, LUA_TTABLE);
    len = lua_rawlen(L, idx);
    if (len > max) luaL_argerror(L, idx, "too many bytes (max 255)");
    for (size_t i = 0; i < len; i++) {
        lua_rawgeti(L, idx, (int)i + 1);
        lua_Integer v = luaL_checkinteger(L, -1);
        lua_pop(L, 1);
        if (v < 0 || v > 255) luaL_argerror(L, idx, "bytes must be in range 0..255");
        buf[i] = (uint8_t)v;
    }
    return len;
}

static size_t i2c_check_count(lua_State* L, int idx) {
    lua_Integer n = luaL_checkinteger(L, idx);
    if (n < 1 || n > SG_I2C_MAX_BYTES) luaL_argerror(L, idx, "byte count must be 1..255");
    return (size_t)n;
}

// i2c.begin([freq_hz]) -> bool. Default 100000; clamped to 10 kHz..1 MHz.
static int l_i2c_begin(lua_State* L) {
    lua_Integer freq = luaL_optinteger(L, 1, 100000);
    if (freq < 10000) freq = 10000;
    if (freq > 1000000) freq = 1000000;
    lua_pushboolean(L, i2c_begin((uint32_t)freq));
    return 1;
}

static int l_i2c_end(lua_State* L) {
    i2c_end();
    return 0;
}

// i2c.write(addr, bytes) -> true if the device ACKed. An empty table just pings the address.
static int l_i2c_write(lua_State* L) {
    uint8_t addr = i2c_check_addr(L, 1);
    uint8_t data[SG_I2C_MAX_BYTES];
    size_t len = i2c_arg_bytes(L, 2, data, sizeof(data));
    i2c_check_active(L);
    lua_pushboolean(L, i2c_write(addr, data, len));
    return 1;
}

// i2c.read(addr, count) -> array of bytes, or nil if the device didn't answer
static int l_i2c_read(lua_State* L) {
    uint8_t addr = i2c_check_addr(L, 1);
    size_t count = i2c_check_count(L, 2);
    i2c_check_active(L);
    uint8_t out[SG_I2C_MAX_BYTES];
    if (!i2c_read(addr, out, count)) {
        lua_pushnil(L);
        return 1;
    }
    push_byte_table(L, out, count);
    return 1;
}

// i2c.writeRead(addr, bytes, count) -> array of bytes or nil. Repeated start between the
// write and the read, which is what most register-based sensors expect.
static int l_i2c_write_read(lua_State* L) {
    uint8_t addr = i2c_check_addr(L, 1);
    uint8_t data[SG_I2C_MAX_BYTES];
    size_t wlen = i2c_arg_bytes(L, 2, data, sizeof(data));
    size_t count = i2c_check_count(L, 3);
    i2c_check_active(L);
    uint8_t out[SG_I2C_MAX_BYTES];
    if (!i2c_write_read(addr, data, wlen, out, count)) {
        lua_pushnil(L);
        return 1;
    }
    push_byte_table(L, out, count);
    return 1;
}

// i2c.scan() -> array of the addresses that ACKed
static int l_i2c_scan(lua_State* L) {
    i2c_check_active(L);
    uint8_t found[120];
    int n = i2c_scan(found, (int)sizeof(found));
    push_byte_table(L, found, (size_t)n);
    return 1;
}

//UI Bindings
static int l_draw_status_bar(lua_State* L) {
    status_bar_draw();
    return 0;
}

static int l_list_clear(lua_State* L) {
    list_clear();
    return 0;
}

static int l_list_add_item(lua_State* L) {
    const char* text = luaL_checkstring(L, 1);
    list_add_item(text);
    return 0;
}

static int l_list_draw(lua_State* L) {
    list_draw();
    return 0;
}

static int l_list_handle_key(lua_State* L) {
    int key = luaL_checkinteger(L, 1);
    int result = list_handle_key((char)key);
    lua_pushinteger(L, result);
    return 1;
}

static int l_list_get_selected_index(lua_State* L) {
    lua_pushinteger(L, list_get_selected_index());
    return 1;
}

static int l_list_get_selected_text(lua_State* L) {
    lua_pushstring(L, list_get_selected_text());
    return 1;
}

static int l_text_input_start(lua_State* L) {
    const char* prompt = luaL_checkstring(L, 1);
    bool mask = lua_toboolean(L, 2);
    text_input_start(prompt, mask);
    return 0;
}

static int l_text_input_draw(lua_State* L) {
    text_input_draw();
    return 0;
}

static int l_text_input_handle_key(lua_State* L) {
    int key = luaL_checkinteger(L, 1);
    lua_pushinteger(L, text_input_handle_key((char)key));
    return 1;
}

static int l_text_input_get_value(lua_State* L) {
    lua_pushstring(L, text_input_get_value());
    return 1;
}

static int l_clear_screen(lua_State* L) {
    lua_gfx_target([&](lgfx::LGFXBase& gfx) {
        gfx.fillRect(0, 20, 240, 115, 0x0);
    });
    return 0;
}

static int l_draw_text(lua_State* L) {
    const char* text = luaL_checkstring(L, 1);
    int x = luaL_checkinteger(L, 2);
    int y = luaL_checkinteger(L, 3);
    int size = luaL_optinteger(L, 4, 2);
    if(size < 1){size = 1;}
    uint16_t color = luaL_optinteger(L, 5, 0xFFFF);
    lua_gfx_target([&](lgfx::LGFXBase& gfx) {
        gfx.setTextColor(color, BLACK);
        gfx.setTextSize(size);
        gfx.drawString(text, x, y);
    });
    return 0;
}

static int l_set_color(lua_State* L) {
    g_draw_color = (uint32_t)luaL_checkinteger(L, 1);
    return 0;
}

static int l_draw_rect_full(lua_State* L) {
    int x = luaL_checkinteger(L, 1);
    int y = luaL_checkinteger(L, 2);
    int w = luaL_checkinteger(L, 3);
    int h = luaL_checkinteger(L, 4);
    lua_gfx_target([&](lgfx::LGFXBase& gfx) {
        gfx.fillRect(x, y, w, h, g_draw_color);
    });
    return 0;
}

static int l_draw_rect(lua_State* L) {
    int x = luaL_checkinteger(L, 1);
    int y = luaL_checkinteger(L, 2);
    int w = luaL_checkinteger(L, 3);
    int h = luaL_checkinteger(L, 4);
    lua_gfx_target([&](lgfx::LGFXBase& gfx) {
        gfx.drawRect(x, y, w, h, g_draw_color);
    });
    return 0;
}

static int l_draw_line(lua_State* L) {
    int x0 = luaL_checkinteger(L, 1);
    int y0 = luaL_checkinteger(L, 2);
    int x1 = luaL_checkinteger(L, 3);
    int y1 = luaL_checkinteger(L, 4);
    lua_gfx_target([&](lgfx::LGFXBase& gfx) {
        gfx.drawLine(x0, y0, x1, y1, g_draw_color);
    });
    return 0;
}

static int l_draw_triangle(lua_State* L) {
    int x0 = luaL_checkinteger(L, 1);
    int y0 = luaL_checkinteger(L, 2);
    int x1 = luaL_checkinteger(L, 3);
    int y1 = luaL_checkinteger(L, 4);
    int x2 = luaL_checkinteger(L, 5);
    int y2 = luaL_checkinteger(L, 6);
    lua_gfx_target([&](lgfx::LGFXBase& gfx) {
        gfx.drawTriangle(x0, y0, x1, y1, x2, y2, g_draw_color);
    });
    return 0;
}

static int l_draw_triangle_full(lua_State* L) {
    int x0 = luaL_checkinteger(L, 1);
    int y0 = luaL_checkinteger(L, 2);
    int x1 = luaL_checkinteger(L, 3);
    int y1 = luaL_checkinteger(L, 4);
    int x2 = luaL_checkinteger(L, 5);
    int y2 = luaL_checkinteger(L, 6);
    lua_gfx_target([&](lgfx::LGFXBase& gfx) {
        gfx.fillTriangle(x0, y0, x1, y1, x2, y2, g_draw_color);
    });
    return 0;
}

static int l_draw_circle(lua_State* L) {
    int x = luaL_checkinteger(L, 1);
    int y = luaL_checkinteger(L, 2);
    int r = luaL_checkinteger(L, 3);
    lua_gfx_target([&](lgfx::LGFXBase& gfx) {
        gfx.drawCircle(x, y, r, g_draw_color);
    });
    return 0;
}

static int l_draw_circle_full(lua_State* L) {
    int x = luaL_checkinteger(L, 1);
    int y = luaL_checkinteger(L, 2);
    int r = luaL_checkinteger(L, 3);
    lua_gfx_target([&](lgfx::LGFXBase& gfx) {
        gfx.fillCircle(x, y, r, g_draw_color);
    });
    return 0;
}

static int l_file_browser_start(lua_State* L) {
    const char* path = luaL_checkstring(L, 1);
    bool folder_select_mode = lua_toboolean(L, 2);
    const char* ext = luaL_optstring(L, 3, ".ir"); // optional: file extension to list
    file_browser_start(path, folder_select_mode, ext);
    return 0;
}
static int l_file_browser_draw(lua_State* L) {
    file_browser_draw();
    return 0;
}
static int l_file_browser_handle_key(lua_State* L) {
    int key = luaL_checkinteger(L, 1);
    lua_pushinteger(L, file_browser_handle_key((char)key));
    return 1;
}
static int l_file_browser_get_selected_path(lua_State* L) {
    lua_pushstring(L, file_browser_get_selected_path());
    return 1;
}

void lua_push_json_value(lua_State* L, JsonVariantConst v) {
    if (v.is<JsonObjectConst>()) {
        lua_newtable(L);
        for (JsonPairConst kv : v.as<JsonObjectConst>()) {
            lua_pushstring(L, kv.key().c_str());
            lua_push_json_value(L, kv.value());
            lua_settable(L, -3);
        }
    } else if (v.is<JsonArrayConst>()) {
        lua_newtable(L);
        int i = 1;
        for (JsonVariantConst elem : v.as<JsonArrayConst>()) {
            lua_push_json_value(L, elem);
            lua_rawseti(L, -2, i++);
        }
    } else if (v.is<bool>()) {
        lua_pushboolean(L, v.as<bool>());
    } else if (v.is<lua_Number>()) {
        lua_pushnumber(L, v.as<lua_Number>());
    } else if (v.is<const char*>()) {
        lua_pushstring(L, v.as<const char*>());
    } else {
        lua_pushnil(L);
    }
}

static portMUX_TYPE espnow_rx_mux = portMUX_INITIALIZER_UNLOCKED;
static bool espnow_rx_available = false;
static uint8_t espnow_rx_mac[6];
static uint8_t espnow_rx_data[ESP_NOW_MAX_DATA_LEN];
static int espnow_rx_length = 0;

static void l_espnow_on_receive(const uint8_t* mac, const uint8_t* data, int length) {
    if (!mac || !data || length < 0 || length > ESP_NOW_MAX_DATA_LEN) return;

    portENTER_CRITICAL(&espnow_rx_mux);
    std::memcpy(espnow_rx_mac, mac, sizeof(espnow_rx_mac));
    std::memcpy(espnow_rx_data, data, length);
    espnow_rx_length = length;
    espnow_rx_available = true;
    portEXIT_CRITICAL(&espnow_rx_mux);
}

static int hex_digit_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// Parses "AA:BB:CC:DD:EE:FF" by hand. (sscanf pulled ~20 KB of scanf code into the firmware
// and nothing else in the project uses it.)
static bool l_espnow_parse_mac(lua_State* L, int index, uint8_t* mac) {
    size_t length = 0;
    const char* text = luaL_checklstring(L, index, &length);
    bool valid = (length == 17);

    for (size_t i = 0; valid && i < 6; i++) {
        int hi = hex_digit_value(text[i * 3]);
        int lo = hex_digit_value(text[i * 3 + 1]);
        if (hi < 0 || lo < 0) valid = false;
        if (i < 5 && text[i * 3 + 2] != ':') valid = false;
        if (valid) mac[i] = static_cast<uint8_t>((hi << 4) | lo);
    }

    if (!valid) {
        luaL_argerror(L, index, "MAC address must use the format AA:BB:CC:DD:EE:FF");
        return false;
    }
    return true;
}

static int l_espnow_add_peer(lua_State* L) {
    uint8_t mac[6];
    l_espnow_parse_mac(L, 1, mac);
    lua_pushboolean(L, espnow_add_peer(mac));
    return 1;
}

static int l_espnow_send(lua_State* L) {
    uint8_t mac[6];
    l_espnow_parse_mac(L, 1, mac);
    size_t length = 0;
    const char* data = luaL_checklstring(L, 2, &length);
    lua_pushboolean(L, espnow_send(mac, reinterpret_cast<const uint8_t*>(data), length));
    return 1;
}

static int l_espnow_receive(lua_State* L) {
    uint8_t mac[6];
    uint8_t data[ESP_NOW_MAX_DATA_LEN];
    int length;

    portENTER_CRITICAL(&espnow_rx_mux);
    if (!espnow_rx_available) {
        portEXIT_CRITICAL(&espnow_rx_mux);
        lua_pushnil(L);
        return 1;
    }
    std::memcpy(mac, espnow_rx_mac, sizeof(mac));
    length = espnow_rx_length;
    std::memcpy(data, espnow_rx_data, length);
    espnow_rx_available = false;
    portEXIT_CRITICAL(&espnow_rx_mux);

    char mac_text[18];
    std::snprintf(mac_text, sizeof(mac_text), "%02X:%02X:%02X:%02X:%02X:%02X",
                  mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    lua_createtable(L, 0, 2);
    lua_pushstring(L, mac_text);
    lua_setfield(L, -2, "mac");
    lua_pushlstring(L, reinterpret_cast<const char*>(data), length);
    lua_setfield(L, -2, "data");
    return 1;
}

static void push_http_response(lua_State* L, const HttpResponse& response) {
    lua_createtable(L, 0, 4);

    lua_pushinteger(L, response.status_code);
    lua_setfield(L, -2, "status_code");

    lua_pushboolean(L, response.ok);
    lua_setfield(L, -2, "ok");

    if (!response.body.empty()) {
        lua_pushstring(L, response.body.c_str());
        lua_setfield(L, -2, "body");
    } else {
        lua_pushstring(L, "");
        lua_setfield(L, -2, "body");
    }

    if (!response.error.empty()) {
        lua_pushstring(L, response.error.c_str());
        lua_setfield(L, -2, "error");
    } else {
        lua_pushstring(L, "");
        lua_setfield(L, -2, "error");
    }
}

static int l_http_fetch(lua_State* L) {
    const char* url = luaL_checkstring(L, 1);
    int timeout_ms = luaL_optinteger(L, 2, 10000);

    HttpResponse response = http_fetch(url, timeout_ms);
    lua_core_watchdog_kick(); // blocking network time doesn't count against the script
    push_http_response(L, response);
    return 1;
}

static int l_http_fetch_start(lua_State* L) {
    const char* url = luaL_checkstring(L, 1);
    int timeout_ms = luaL_optinteger(L, 2, 10000);
    const char* err = nullptr;

    if (!http_fetch_start(url, timeout_ms, &err)) {
        lua_pushnil(L);
        lua_pushstring(L, err ? err : "could not start HTTP request");
        return 2;
    }
    lua_pushboolean(L, true);
    return 1;
}

static int l_http_fetch_status(lua_State* L) {
    lua_pushstring(L, http_fetch_status());
    return 1;
}

static int l_http_fetch_result(lua_State* L) {
    HttpResponse response;
    const char* err = nullptr;
    if (!http_fetch_result(response, &err)) {
        lua_pushnil(L);
        lua_pushstring(L, err ? err : "HTTP request result is not ready");
        return 2;
    }

    push_http_response(L, response);
    return 1;
}

static int l_json_parse(lua_State* L) {
    const char* text = nullptr;
    bool popped_body = false;

    if (lua_isstring(L, 1)) {
        text = lua_tostring(L, 1);
    } else if (lua_istable(L, 1)) {
        lua_getfield(L, 1, "body");
        if (!lua_isstring(L, -1)) {
            lua_pop(L, 1);
            lua_pushnil(L);
            lua_pushstring(L, "json_parse expected a JSON string or an http_fetch result table");
            return 2;
        }
        text = lua_tostring(L, -1);
        popped_body = true;
    } else {
        return luaL_argerror(L, 1, "string or http_fetch result table expected");
    }

    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, text);

    // Clean up the pushed "body" string from stack after parsing finishes
    if (popped_body) {
        lua_remove(L, -1);
    }

    if (err) {
        lua_pushnil(L);
        lua_pushstring(L, err.c_str());
        return 2;
    }

    lua_push_json_value(L, doc.as<JsonVariantConst>());
    return 1;
}

// -----NFC Bindings (CC1101 + NFC cap)-------
// Plain structs only: luaL_error longjmps and would skip C++ destructors.

// nfc.available() -> true if the CC1101 + NFC cap was found at boot
static int l_nfc_available(lua_State* L) {
    lua_pushboolean(L, nfc_service_available());
    return 1;
}

// nfc.scan([timeout_ms]) -> card table | nil | nil, error
// One polling round (default 60 ms, 10..1000, blocks for that long when no card is there).
// Call it from update(). The first call also starts the NFC chip and turns the RF field on.
//   card = { tech="A", type="NTAG 215", uid="04:A2:B3:C4", uid_len=4, atqa=68, sak=0,
//            user_size=504, total_size=540, iso14443_4=false, identified=true }
// nil with no second value means "no card"; nil + message means NFC is unavailable or failed.
static int l_nfc_scan(lua_State* L) {
    lua_Integer timeout = luaL_optinteger(L, 1, 60);
    if (timeout < 10) timeout = 10;
    if (timeout > 1000) timeout = 1000;

    NfcCardInfo card = {};
    const char* err = nullptr;
    NfcScanStatus status = nfc_service_scan(card, (uint32_t)timeout, &err);
    lua_core_watchdog_kick(); // time spent polling doesn't count against the script

    if (status == NFC_SCAN_ERROR) {
        lua_pushnil(L);
        lua_pushstring(L, err ? err : "NFC error");
        return 2;
    }
    if (status == NFC_SCAN_NONE) {
        lua_pushnil(L);
        return 1;
    }

    lua_createtable(L, 0, 9);
    lua_pushstring(L, card.tech);
    lua_setfield(L, -2, "tech");
    lua_pushstring(L, card.type);
    lua_setfield(L, -2, "type");
    lua_pushstring(L, card.uid);
    lua_setfield(L, -2, "uid");
    set_int_field(L, "uid_len", card.uid_len);
    set_int_field(L, "atqa", card.atqa);
    set_int_field(L, "sak", card.sak);
    set_int_field(L, "user_size", card.user_size);
    set_int_field(L, "total_size", card.total_size);
    lua_pushboolean(L, card.iso14443_4);
    lua_setfield(L, -2, "iso14443_4");
    lua_pushboolean(L, card.identified);
    lua_setfield(L, -2, "identified");
    lua_pushboolean(L, card.readable);
    lua_setfield(L, -2, "readable");
    lua_pushboolean(L, card.needs_key);
    lua_setfield(L, -2, "needs_key");
    set_int_field(L, "unit", card.unit);
    set_int_field(L, "blocks", card.blocks);
    set_int_field(L, "first_user", card.first_user);
    set_int_field(L, "last_user", card.last_user);
    return 1;
}

// nfc.stop() -> RF field off. Also done automatically when the app closes.
static int l_nfc_stop(lua_State* L) {
    nfc_service_stop();
    return 0;
}

// Parses the optional access table at `idx`: { key = "FFFFFFFFFFFF", keyType = "A"|"B", force = true }
// Only POD locals here: luaL_error longjmps and would skip C++ destructors.
static int nfc_hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void nfc_parse_access(lua_State* L, int idx, NfcAccess& acc) {
    memset(&acc, 0, sizeof(acc));
    if (lua_isnoneornil(L, idx)) return;
    luaL_checktype(L, idx, LUA_TTABLE);

    lua_getfield(L, idx, "key");
    if (!lua_isnil(L, -1)) {
        size_t len = 0;
        const char* s = luaL_checklstring(L, -1, &len);
        if (len != 12) luaL_argerror(L, idx, "key must be 12 hex digits");
        for (int i = 0; i < 6; i++) {
            int hi = nfc_hex_nibble(s[2 * i]);
            int lo = nfc_hex_nibble(s[2 * i + 1]);
            if (hi < 0 || lo < 0) luaL_argerror(L, idx, "key must be 12 hex digits");
            acc.key[i] = (uint8_t)((hi << 4) | lo);
        }
        acc.has_key = true;
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "keyType");
    if (!lua_isnil(L, -1)) {
        const char* t = luaL_checkstring(L, -1);
        acc.key_b = (t[0] == 'B' || t[0] == 'b');
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "force");
    acc.force = lua_toboolean(L, -1);
    lua_pop(L, 1);
}

// nfc.read(block [, access]) -> string | nil, error
// Reads one block of the card found by the last nfc.scan(): 16 bytes (MIFARE Classic) or 4 bytes
// (one Ultralight/NTAG page), as a binary string. Classic needs a key per sector:
//   access = { key = "FFFFFFFFFFFF" (default), keyType = "A" | "B" }
static int l_nfc_read(lua_State* L) {
    lua_Integer block = luaL_checkinteger(L, 1);
    if (block < 0 || block > 255) return luaL_argerror(L, 1, "block must be 0..255");

    NfcAccess acc;
    nfc_parse_access(L, 2, acc);

    uint8_t data[16] = {};
    uint8_t len = 0;
    const char* err = nullptr;
    bool ok = nfc_service_read_block((uint16_t)block, acc, data, &len, &err);
    lua_core_watchdog_kick();

    if (!ok) {
        lua_pushnil(L);
        lua_pushstring(L, err ? err : "read failed");
        return 2;
    }
    lua_pushlstring(L, (const char*)data, len);
    return 1;
}

// nfc.write(block, data [, access]) -> true | nil, error
// Writes exactly one block (16 bytes) / page (4 bytes). Protected blocks (block 0, MIFARE sector
// trailers, NTAG config/lock pages) are refused, and the data is read back and verified, unless
// access.force = true. A forced write to a trailer or lock page can make a card unusable.
static int l_nfc_write(lua_State* L) {
    lua_Integer block = luaL_checkinteger(L, 1);
    if (block < 0 || block > 255) return luaL_argerror(L, 1, "block must be 0..255");
    size_t len = 0;
    const char* data = luaL_checklstring(L, 2, &len);
    if (len != 4 && len != 16) return luaL_argerror(L, 2, "data must be 4 or 16 bytes");

    NfcAccess acc;
    nfc_parse_access(L, 3, acc);

    const char* err = nullptr;
    bool ok = nfc_service_write_block((uint16_t)block, (const uint8_t*)data, (uint8_t)len, acc, &err);
    lua_core_watchdog_kick();

    if (!ok) {
        lua_pushnil(L);
        lua_pushstring(L, err ? err : "write failed");
        return 2;
    }
    lua_pushboolean(L, 1);
    return 1;
}

// ---- NFC emulation (NTAG 2xx / MIFARE Ultralight only - see nfc_service.h) ----

// nfc.emulateMemSize(type) -> integer | nil
// How many bytes of memory nfc.emulateStart() needs for this type, or nil if the type can't be
// emulated (only "MIFARE Ultralight" and the NTAG 2xx family can - not MIFARE Classic).
static int l_nfc_emulate_mem_size(lua_State* L) {
    const char* type = luaL_checkstring(L, 1);
    uint32_t size = nfc_service_emulate_memory_size(type);
    if (size == 0) {
        lua_pushnil(L);
        return 1;
    }
    lua_pushinteger(L, (lua_Integer)size);
    return 1;
}

// Parses a UID string, with or without ":" separators (the same format nfc.scan()'s card.uid
// uses), into bytes. Returns the byte count (4 or 7), or 0 if it isn't a valid UID of one of
// those lengths.
static uint8_t nfc_parse_uid(const char* s, uint8_t* out) {
    uint8_t n = 0;
    while (*s && n < 10) {
        if (*s == ':') { s++; continue; }
        int hi = nfc_hex_nibble(s[0]);
        int lo = (s[0] && s[1]) ? nfc_hex_nibble(s[1]) : -1;
        if (hi < 0 || lo < 0) return 0;
        out[n++] = (uint8_t)((hi << 4) | lo);
        s += 2;
    }
    if (*s) return 0;   // leftover input (odd-length hex, or too many bytes)
    return n;
}

// nfc.emulateStart(type, uid, data) -> true | nil, error
// Starts emulating a tag. `type` is one of the strings nfc.scan() returns ("NTAG 213",
// "MIFARE Ultralight", ...) - only NTAG 2xx and "MIFARE Ultralight" can be emulated, not MIFARE
// Classic or anything else. `uid` is 4 or 7 bytes of hex, with or without ":" (e.g. straight from
// a previous card.uid). `data` is the tag's starting memory as a binary string (e.g. read with
// storage_read_bytes from a dump); it is copied, so it may be shorter than
// nfc.emulateMemSize(type) (the rest reads back as zero) but not longer.
// The chip can only be a reader or a tag at a time: this ends any nfc.scan() session, and
// nfc.emulateStop() (or the app closing) ends emulation and switches back to reader mode.
static int l_nfc_emulate_start(lua_State* L) {
    const char* type = luaL_checkstring(L, 1);
    const char* uid_str = luaL_checkstring(L, 2);
    size_t data_len = 0;
    const char* data = luaL_checklstring(L, 3, &data_len);

    uint8_t uid[10] = {};
    uint8_t uid_len = nfc_parse_uid(uid_str, uid);
    if (uid_len != 4 && uid_len != 7) {
        return luaL_argerror(L, 2, "uid must be 4 or 7 bytes of hex, e.g. \"04A1B2C3\" or \"04:A1:B2:C3\"");
    }

    const char* err = nullptr;
    bool ok = nfc_service_emulate_start(type, uid, uid_len, (const uint8_t*)data, (uint32_t)data_len, &err);
    lua_core_watchdog_kick();

    if (!ok) {
        lua_pushnil(L);
        lua_pushstring(L, err ? err : "failed to start emulation");
        return 2;
    }
    lua_pushboolean(L, 1);
    return 1;
}

// nfc.emulateUpdate() - no longer needed for normal use: the firmware's own main loop now
// drives this automatically (a reader's activation cycle can finish in single-digit
// milliseconds, too tight for an app's own update() cadence to catch reliably). Kept callable
// for manual testing; calling it is harmless, just a redundant extra poll.
static int l_nfc_emulate_update(lua_State* L) {
    nfc_service_emulate_update();
    return 0;
}

// nfc.emulateActive() -> true while a tag is being emulated
static int l_nfc_emulate_active(lua_State* L) {
    lua_pushboolean(L, nfc_service_emulate_active());
    return 1;
}

// nfc.emulateState() -> "off"|"idle"|"ready"|"active"|"halt" while emulating, "" otherwise.
// idle/ready/active/halt all mean a reader is there right now; "off" means still waiting for one.
static int l_nfc_emulate_state(lua_State* L) {
    lua_pushstring(L, nfc_service_emulate_state());
    return 1;
}

// nfc.emulateStop() - ends emulation and switches the chip back to reader mode. Also done
// automatically when the app closes. Safe to call at any time.
static int l_nfc_emulate_stop(lua_State* L) {
    nfc_service_emulate_stop();
    return 0;
}

// rf.available() -> true if the CC1101 cap was detected at boot
static int l_rf_available(lua_State* L) {
    lua_pushboolean(L, rf_service_available());
    return 1;
}

// rf.start("315"|"433"|"868/915" [, step_hz [, dwell_ms [, start_hz [, end_hz]]]]) -> true | nil, error
static int l_rf_start(lua_State* L) {
    const char* band_name = luaL_checkstring(L, 1);
    RfBand band;
    if (strcmp(band_name, "315") == 0) {
        band = RF_BAND_315;
    } else if (strcmp(band_name, "433") == 0) {
        band = RF_BAND_433;
    } else if (strcmp(band_name, "868/915") == 0) {
        band = RF_BAND_868_915;
    } else {
        return luaL_argerror(L, 1, "band must be \"315\", \"433\", or \"868/915\"");
    }

    const lua_Integer step_hz = luaL_optinteger(L, 2, 200000);
    if (step_hz < 0 || (uint64_t)step_hz > UINT32_MAX) {
        return luaL_argerror(L, 2, "step_hz is out of range");
    }
    const lua_Integer dwell_ms = luaL_optinteger(L, 3, 8);
    if (dwell_ms < 0 || dwell_ms > UINT16_MAX) {
        return luaL_argerror(L, 3, "dwell_ms is out of range");
    }
    const lua_Integer start_hz = luaL_optinteger(L, 4, 0);
    if (start_hz < 0 || (uint64_t)start_hz > UINT32_MAX) {
        return luaL_argerror(L, 4, "start_hz is out of range");
    }
    const lua_Integer end_hz = luaL_optinteger(L, 5, 0);
    if (end_hz < 0 || (uint64_t)end_hz > UINT32_MAX) {
        return luaL_argerror(L, 5, "end_hz is out of range");
    }

    const char* err = nullptr;
    if (!rf_service_start(band, (uint32_t)step_hz, (uint16_t)dwell_ms,
                          (uint32_t)start_hz, (uint32_t)end_hz, &err)) {
        lua_pushnil(L);
        lua_pushstring(L, err ? err : "RF scan failed to start");
        return 2;
    }
    lua_pushboolean(L, 1);
    return 1;
}

// rf.poll() -> { frequency_hz, rssi_dbm, index, count } | nil | nil, error
static int l_rf_poll(lua_State* L) {
    RfSample sample = {};
    const char* err = nullptr;
    if (!rf_service_poll(sample, &err)) {
        lua_pushnil(L);
        if (err) {
            lua_pushstring(L, err);
            return 2;
        }
        return 1;
    }

    lua_createtable(L, 0, 4);
    lua_pushinteger(L, sample.frequency_hz);
    lua_setfield(L, -2, "frequency_hz");
    lua_pushnumber(L, sample.rssi_dbm);
    lua_setfield(L, -2, "rssi_dbm");
    lua_pushinteger(L, sample.index);
    lua_setfield(L, -2, "index");
    lua_pushinteger(L, sample.count);
    lua_setfield(L, -2, "count");
    return 1;
}

// rf.stop() -> stop receiving and leave the CC1101 in standby
static int l_rf_stop(lua_State* L) {
    rf_service_stop();
    return 0;
}

// rf.startPulse("315"|"433"|"868/915", frequency_hz [, bandwidth_hz]) -> true | nil, error
static int l_rf_start_pulse(lua_State* L) {
    const char* band_name = luaL_checkstring(L, 1);
    RfBand band;
    if (strcmp(band_name, "315") == 0) {
        band = RF_BAND_315;
    } else if (strcmp(band_name, "433") == 0) {
        band = RF_BAND_433;
    } else if (strcmp(band_name, "868/915") == 0) {
        band = RF_BAND_868_915;
    } else {
        return luaL_argerror(L, 1, "band must be \"315\", \"433\", or \"868/915\"");
    }

    const lua_Integer frequency_hz = luaL_checkinteger(L, 2);
    if (frequency_hz < 0 || (uint64_t)frequency_hz > UINT32_MAX) {
        return luaL_argerror(L, 2, "frequency_hz is out of range");
    }
    const lua_Integer bandwidth_hz = luaL_optinteger(L, 3, 812000);
    if (bandwidth_hz < 0 || (uint64_t)bandwidth_hz > UINT32_MAX) {
        return luaL_argerror(L, 3, "bandwidth_hz is out of range");
    }

    const char* err = nullptr;
    if (!rf_service_start_pulse(band, (uint32_t)frequency_hz,
                                (uint32_t)bandwidth_hz, &err)) {
        lua_pushnil(L);
        lua_pushstring(L, err ? err : "RF pulse receive failed to start");
        return 2;
    }
    lua_pushboolean(L, 1);
    return 1;
}

// rf.pollPulse() -> { frequency_hz, rssi_dbm, duration_us, level } | nil | nil, error
static int l_rf_poll_pulse(lua_State* L) {
    RfPulse pulse = {};
    const char* err = nullptr;
    if (!rf_service_poll_pulse(pulse, &err)) {
        lua_pushnil(L);
        if (err) {
            lua_pushstring(L, err);
            return 2;
        }
        return 1;
    }

    lua_createtable(L, 0, 4);
    lua_pushinteger(L, pulse.frequency_hz);
    lua_setfield(L, -2, "frequency_hz");
    lua_pushnumber(L, pulse.rssi_dbm);
    lua_setfield(L, -2, "rssi_dbm");
    lua_pushinteger(L, pulse.duration_us);
    lua_setfield(L, -2, "duration_us");
    lua_pushboolean(L, pulse.level);
    lua_setfield(L, -2, "level");
    return 1;
}

static const luaL_Reg rf_lib[] = {
    {"available", l_rf_available},
    {"start", l_rf_start},
    {"poll", l_rf_poll},
    {"stop", l_rf_stop},
    {"startPulse", l_rf_start_pulse},
    {"pollPulse", l_rf_poll_pulse},
    {NULL, NULL}
};

static const luaL_Reg nfc_lib[] = {
    {"available", l_nfc_available},
    {"scan", l_nfc_scan},
    {"read", l_nfc_read},
    {"write", l_nfc_write},
    {"stop", l_nfc_stop},
    {"emulateMemSize", l_nfc_emulate_mem_size},
    {"emulateStart", l_nfc_emulate_start},
    {"emulateUpdate", l_nfc_emulate_update},
    {"emulateActive", l_nfc_emulate_active},
    {"emulateState", l_nfc_emulate_state},
    {"emulateStop", l_nfc_emulate_stop},
    {NULL, NULL}
};

static const luaL_Reg cnfig_lib[] = {
    {"setThemeColor", l_config_set_theme_color},
    {"setBootDelay", l_config_set_boot_delay},
    {"setTimezone", l_config_set_timezone},
    {"setSleepTimeout", l_config_set_sleep_timeout},
    {"getSleepTimeout", l_config_get_sleep_timeout},
    {"setAppSleepTimeout", l_config_set_app_sleep_timeout},
    {"getAppSleepTimeout", l_config_get_app_sleep_timeout},
    {NULL, NULL}
};

static const luaL_Reg gpio_lib[] = {
    {"read", l_gpio_read},
    {"write", l_gpio_write},
    {NULL, NULL}
};

static const luaL_Reg ir_lib[] = {
    {"sendProtocol", l_ir_send_protocol},
    {"sendRaw", l_ir_send_raw},
    {"receiveAvbl", l_ir_receive_available},
    {"receiveGetRes", l_ir_receive_get_result},
    {"receiveResume", l_ir_receive_resume},
    {"receiveGetAddress", l_ir_receive_get_address},
    {"receiveGetCmd", l_ir_receive_get_command},
    {"receiveGetProtocol", l_ir_receive_get_protocol},
    {NULL, NULL}
};

static const luaL_Reg sys_lib[] = {
    {"serialPrint", l_serial_print},
    {"millis", l_millis},
    {"keyPressed", l_key_is_pressed},
    {"getImu", l_get_imu},
    {"sleep", l_sys_sleep},
    {"setSleepTimeout", l_sys_set_sleep_timeout},
    {"getSleepTimeout", l_sys_get_sleep_timeout},
    {"appDir", l_sys_app_dir},
    {"ntpSynced", l_sys_ntp_synced},
    {"epoch", l_sys_epoch},
    {"time", l_sys_time},
    {NULL, NULL}
};

static const luaL_Reg wifi_lib[] = {
    {"connect", l_wifi_connect},
    {"connected", l_wifi_is_connected},
    {"getIP", l_wifi_get_ip},
    {"disconnect", l_wifi_disconnect},
    {"getRssi", l_wifi_get_rssi},
    {"addNetwork", l_wifi_add_network},
    {"setAutoconnect", l_wifi_set_autoconnect},
    {"getAutoconnect", l_wifi_get_autoconnect},
    {"getSSID", l_wifi_get_ssid},
    {"remNetwork", l_wifi_remove_network},
    {"getNetworkCount", l_wifi_get_network_count},
    {"getNetworkSSID", l_wifi_get_network_ssid},
    {"scanStart", l_wifi_scan_start},
    {"scanStatus", l_wifi_scan_status},
    {"scanCount", l_wifi_scan_count},
    {"scanGet", l_wifi_scan_get},
    {NULL, NULL}
};

static const luaL_Reg ble_lib[] = {
    {"scanStart", l_ble_scan_start},
    {"scanStatus", l_ble_scan_status},
    {"scanCount", l_ble_scan_count},
    {"scanGet", l_ble_scan_get},
    {"parseAdvert", l_ble_parse_advertisement},
    {NULL, NULL}
};

static const luaL_Reg espnow_lib[] = {
    {"addPeer", l_espnow_add_peer},
    {"send", l_espnow_send},
    {"receive", l_espnow_receive},
    {NULL, NULL}
};

static const luaL_Reg http_lib[] = {
    {"fetch", l_http_fetch},
    {"fetchStart", l_http_fetch_start},
    {"fetchStatus", l_http_fetch_status},
    {"fetchResult", l_http_fetch_result},
    {"jsonParse", l_json_parse},
    {NULL, NULL}
};

// -----Sound Bindings-------

// snd.tone(freq_hz, duration_ms, [volume]) -> bool
// volume is 0.0..1.0 (default 1.0) and scales inside the user's global volume.
// Returns false if the user has the device muted. A new tone replaces the previous one.
static int l_snd_tone(lua_State* L) {
    lua_Number freq = luaL_checknumber(L, 1);
    lua_Integer ms = luaL_checkinteger(L, 2);
    lua_Number vol = luaL_optnumber(L, 3, 1.0);

    if (freq < 20) freq = 20;
    if (freq > 10000) freq = 10000;
    if (ms < 1) ms = 1;
    if (ms > 60000) ms = 60000;

    lua_pushboolean(L, sound_app_tone((float)freq, (uint32_t)ms, (float)vol));
    return 1;
}

static int l_snd_stop(lua_State* L) {
    sound_stop();
    return 0;
}

static int l_snd_is_playing(lua_State* L) {
    lua_pushboolean(L, sound_app_is_playing());
    return 1;
}

// snd.volume() -> the user's global volume, 0 (muted) .. 10. Read-only.
static int l_snd_volume(lua_State* L) {
    lua_pushinteger(L, sound_get_level());
    return 1;
}

static const luaL_Reg snd_lib[] = {
    {"tone", l_snd_tone},
    {"stop", l_snd_stop},
    {"isPlaying", l_snd_is_playing},
    {"volume", l_snd_volume},
    {NULL, NULL}
};

static const luaL_Reg i2c_lib[] = {
    {"begin", l_i2c_begin},
    {"close", l_i2c_end},
    {"write", l_i2c_write},
    {"read", l_i2c_read},
    {"writeRead", l_i2c_write_read},
    {"scan", l_i2c_scan},
    {NULL, NULL}
};

static const luaL_Reg gfx_lib[] = {
    {"setFramebuffer", l_gfx_set_framebuffer},
    {"listClr", l_list_clear},
    {"listAddItem", l_list_add_item},
    {"listDraw", l_list_draw},
    {"listHandleKey", l_list_handle_key},
    {"listGetSelIndex", l_list_get_selected_index},
    {"listGetSelText", l_list_get_selected_text},
    {"drawStatusBar", l_draw_status_bar},
    {"drawText", l_draw_text},
    {"clearScreen", l_clear_screen},
    {"setColor", l_set_color},
    {"drawRect", l_draw_rect},
    {"drawRectF", l_draw_rect_full},
    {"drawLine", l_draw_line},
    {"drawTri", l_draw_triangle},
    {"drawTriF", l_draw_triangle_full},
    {"drawCircle", l_draw_circle},
    {"drawCircleF", l_draw_circle_full},
    {"textInputStart", l_text_input_start},
    {"textInputDraw", l_text_input_draw},
    {"textInputHandleKey", l_text_input_handle_key},
    {"textInputGetVal", l_text_input_get_value},
    {"fileBrowserStart", l_file_browser_start},
    {"fileBrowserDraw", l_file_browser_draw},
    {"fileBrowserHandleKey", l_file_browser_handle_key},
    {"fileBrowserGetSelectedPath", l_file_browser_get_selected_path},
    {NULL, NULL}
};

void register_config_bindings(lua_State* L) {
    luaL_newlib(L, cnfig_lib);
    lua_setglobal(L, "cnfig");
}

void register_gpio_bindings(lua_State* L) {
    luaL_newlib(L, gpio_lib);
    lua_setglobal(L, "gpio");
}

void register_ir_bindings(lua_State* L) {
    luaL_newlib(L, ir_lib);
    lua_setglobal(L, "ir");
}

void register_system_bindings(lua_State* L) {
    luaL_newlib(L, sys_lib);
    lua_setglobal(L, "sys");
}

void register_wifi_bindings(lua_State* L) {
    luaL_newlib(L, wifi_lib);
    lua_setglobal(L, "wifi");
}

void register_ble_bindings(lua_State* L) {
    luaL_newlib(L, ble_lib);
    lua_setglobal(L, "ble");
}

void register_espnow_bindings(lua_State* L) {
    espnow_set_receive_callback(l_espnow_on_receive);
    luaL_newlib(L, espnow_lib);
    lua_setglobal(L, "espnow");
}

void register_http_bindings(lua_State* L) {
    luaL_newlib(L, http_lib);
    lua_setglobal(L, "http");
}

void register_i2c_bindings(lua_State* L) {
    luaL_newlib(L, i2c_lib);
    lua_setglobal(L, "i2c");
}

void register_sound_bindings(lua_State* L) {
    luaL_newlib(L, snd_lib);
    lua_setglobal(L, "snd");
}

void register_nfc_bindings(lua_State* L) {
    luaL_newlib(L, nfc_lib);
    lua_setglobal(L, "nfc");
}

void register_rf_bindings(lua_State* L) {
    luaL_newlib(L, rf_lib);
    lua_setglobal(L, "rf");
}

void registergfx_bindings(lua_State* L) {
    luaL_newlib(L, gfx_lib);
    lua_setglobal(L, "gfx");
}
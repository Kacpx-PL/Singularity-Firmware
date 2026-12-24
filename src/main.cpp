#include <M5Cardputer.h>
#include <cstdlib>
#include <cstring>
#include "core/launch_app.h"
#include "core/input.h"
#include "core/menu.h"
#include "core/status_bar.h"
#include "core/lua_core.h"
#include "modules/storage/storage_service.h"
#include "modules/wifi/wifi.h"
#include "core/paths.h"
#include "core/config.h"
#include "core/power.h"
#include "modules/ir/ir_service.h"
#include "modules/espnow/espnow_service.h"
#include "modules/sound/sound_service.h"
#include "modules/spi_bus/spi_bus.h"
#include "modules/nfc/nfc_service.h"
#include "modules/usb/usb_service.h"

// Loads /singularity/system/wifi_networks.lua.
// - The buffer is sized to the file (a fixed 1 KB buffer used to truncate files with
//   ~a dozen networks, which then failed to parse and got overwritten by the next save).
// - If the file exists but can't be understood, saving is blocked so the user's
//   networks are never replaced by an empty list.
static void load_wifi_settings() {
    const char* path = SG_SYSTEM_DIR "/wifi_networks.lua";
    const size_t max_file_size = 16 * 1024;

    size_t size = storage_get_file_size(path);
    if (size == 0) {
        Serial.println("No wifi_networks.lua found - skipping auto-connect");
        return;
    }
    if (size > max_file_size) {
        Serial.println("[WIFI] wifi_networks.lua is too large to load - saving disabled");
        wifi_block_saving(true);
        return;
    }

    char* buf = (char*)malloc(size + 1);
    if (!buf) {
        Serial.println("[WIFI] out of memory loading wifi_networks.lua - saving disabled");
        wifi_block_saving(true);
        return;
    }

    if (storage_read(path, buf, size + 1)) {
        WifiConfig wcfg = lua_core_load_wifi_config(buf);

        // The file mentions networks but none were parsed => it's broken, don't clobber it.
        if (wcfg.networks.empty() && strstr(buf, "ssid")) {
            Serial.println("[WIFI] wifi_networks.lua could not be parsed - saving disabled");
            wifi_block_saving(true);
        }

        // Apply the file's settings (known networks AND the autoconnect flag) without saving.
        wifi_apply_config(wcfg.networks, wcfg.autoconnect);
        if (wcfg.autoconnect) {
            wifi_start_auto_connect();
        }
    } else {
        Serial.println("[WIFI] could not read wifi_networks.lua - saving disabled");
        wifi_block_saving(true);
    }
    free(buf);
}

void setup() {
    Serial.begin(115200);
    auto cfg = M5.config();
    M5Cardputer.begin(cfg);
    input_init();

    spi_bus_early_init();   // cap CS pins high before the SD card starts talking
    bool sd_ok = storage_init();
    if (!sd_ok) {
        Serial.println("SD card init failed - continuing without SD");
    } else {
        // Wait for SD filesystem to be ready before attempting to access it
        if (!storage_wait_ready(3000)) {
            Serial.println("SD card filesystem timeout");
        }
    }

    spi_bus_detect_cap();   // SPI is up and the SD card is idle: look for the CC1101 cap

    lua_core_init();

    if (!espnow_init()) {
        Serial.println("ESP-NOW init failed");
    }

    config_load();

    power_init();   // starts the idle timer for auto-sleep (needs the loaded sleep_minutes)

    sound_init();   // apply the saved global volume to the speaker

    ir_init();

    lua_core_run_string("math.randomseed(sys.millis())");

    boot_screen();

    menu_init();
    status_bar_draw();

    load_wifi_settings();
}


void loop() {
    M5Cardputer.update();

    // NFC emulation needs polling far tighter than one call per loop iteration can guarantee (a
    // reader's Ready->Active->Halt cycle can complete in single-digit milliseconds, and
    // M5Cardputer.update()/input_read()/menu_update() below easily take 20-30ms on their own) -
    // but doing it from a separate task turned out to be its own can of worms (two tasks writing
    // to Serial at once, a stop handshake that could hang), so instead this bursts several tight
    // calls in a row, still from this one thread, before falling through to the rest of the loop.
    // It won't catch every single activation window, but a reader retries for as long as it's
    // held near the field, so it only needs to land in one of these bursts to get through.
    if (nfc_service_emulate_active()) {
        uint32_t burst_start = millis();
        while (millis() - burst_start < 15) {
            nfc_service_emulate_update();
            delay(1);
        }
    }

    char key = input_read();
    menu_update(key);

    // Send whatever HID reports the running app queued this frame (no-op unless usb.begin() was called).
    usb_service_update();

    // Runs a sleep requested by an app (sys.sleep) and the idle auto-sleep. Blocks while asleep.
    power_tick();
}

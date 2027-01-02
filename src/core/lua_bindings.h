#pragma once

extern "C" {
    #include "lua.h"
}

void register_config_bindings(lua_State* L);
void register_gpio_bindings(lua_State* L);
void register_ir_bindings(lua_State* L);
void register_system_bindings(lua_State* L);
void register_wifi_bindings(lua_State* L);
void register_ble_bindings(lua_State* L);
void register_espnow_bindings(lua_State* L);
void register_http_bindings(lua_State* L);
void register_i2c_bindings(lua_State* L);
void register_sound_bindings(lua_State* L);
void register_nfc_bindings(lua_State* L);
void register_rf_bindings(lua_State* L);
void register_usb_bindings(lua_State* L); // in lua_bindings_usb.cpp
void registergfx_bindings(lua_State* L);
void lua_gfx_frame_begin();
void lua_gfx_frame_end();
void lua_gfx_frame_reset();

void register_storage_bindings(lua_State* L); // in lua_core.cpp
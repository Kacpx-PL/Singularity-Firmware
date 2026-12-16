// Lua bindings for the `usb` namespace (USB HID keyboard / mouse / consumer control).
// The actual USB work lives in modules/usb/usb_service.cpp; everything here just validates
// arguments and queues reports, so no call blocks.
//
// Plain structs only: luaL_error/luaL_argerror longjmp and would skip C++ destructors.

#include "lua_bindings.h"
#include "../modules/usb/usb_service.h"

extern "C" {
    #include "lua.h"
    #include "lauxlib.h"
}

// A key argument is either the integer on_key() gives you (an ASCII code) or a name string
// such as "enter", "esc", "f5", "ctrl", "pagedown".
static void arg_key(lua_State* L, int idx, UsbKey* out) {
    if (lua_type(L, idx) == LUA_TNUMBER) {
        lua_Integer c = lua_tointeger(L, idx);
        if (c < 0 || c > 127 || !usb_key_from_ascii((int)c, out)) {
            luaL_argerror(L, idx, "no HID key for this character code");
        }
        return;
    }
    const char* name = luaL_checkstring(L, idx);
    if (!usb_key_from_name(name, out)) {
        luaL_argerror(L, idx, "unknown key name");
    }
}

// A mouse button argument is a name ("left", "right", "middle", "back", "forward") or a bit mask 1..31.
static uint8_t arg_buttons(lua_State* L, int idx) {
    if (lua_type(L, idx) == LUA_TNUMBER) {
        lua_Integer m = lua_tointeger(L, idx);
        if (m < 1 || m > 31) luaL_argerror(L, idx, "button mask must be 1..31");
        return (uint8_t)m;
    }
    const char* name = luaL_checkstring(L, idx);
    uint8_t m = usb_mouse_button_from_name(name);
    if (m == 0) luaL_argerror(L, idx, "unknown mouse button");
    return m;
}

// usb.begin() -> bool
// Starts the USB HID device. The PC sees the Cardputer re-enumerate as a keyboard + mouse, and
// the USB serial console (sys.serialPrint) goes away until the next reboot. Safe to call again.
static int l_usb_begin(lua_State* L) {
    lua_pushboolean(L, usb_service_begin());
    return 1;
}

// usb.started() -> bool: usb.begin() has been called since boot
static int l_usb_started(lua_State* L) {
    lua_pushboolean(L, usb_service_started());
    return 1;
}

// usb.connected() -> bool: a host has enumerated the device and is awake. Wait for this before typing.
static int l_usb_connected(lua_State* L) {
    lua_pushboolean(L, usb_service_connected());
    return 1;
}

// usb.setLayout("us" | "pl") -> bool
// Which keyboard layout the HOST uses, for usb.kbdWrite. "pl" = Polish (Programmer's), which
// adds ą ć ę ł ń ó ś ź ż (sent as AltGr combos). Stays set until reboot; "us" by default.
static int l_usb_set_layout(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    lua_pushboolean(L, usb_set_layout(name));
    return 1;
}

static int l_usb_get_layout(lua_State* L) {
    lua_pushstring(L, usb_get_layout());
    return 1;
}

// usb.kbdWrite(text) -> bool
// Types a UTF-8 string ("\n" = Enter, "\t" = Tab). All of it is queued or none of it (false if
// not connected or the queue is full - about 250 characters fit at once; check usb.kbdPending()).
// Characters the current layout can't type are skipped.
static int l_usb_kbd_write(lua_State* L) {
    size_t len = 0;
    const char* text = luaL_checklstring(L, 1, &len);
    lua_pushboolean(L, usb_kbd_write(text, len));
    return 1;
}

// usb.kbdPress(key) / usb.kbdRelease(key) / usb.kbdTap(key) -> bool
// key = on_key() integer, or a name: "enter" "esc" "tab" "backspace" "delete" "space" "up" "down"
// "left" "right" "home" "end" "pageup" "pagedown" "insert" "capslock" "printscreen" "f1".."f24"
// and the modifiers "ctrl" "shift" "alt" "altgr" "gui" (+ "l"/"r" prefixed variants).
// kbdPress holds a key until kbdRelease / kbdReleaseAll / the app closes (max 6 keys + modifiers).
static int l_usb_kbd_press(lua_State* L) {
    UsbKey key;
    arg_key(L, 1, &key);
    lua_pushboolean(L, usb_kbd_press(key));
    return 1;
}

static int l_usb_kbd_release(lua_State* L) {
    UsbKey key;
    arg_key(L, 1, &key);
    lua_pushboolean(L, usb_kbd_release(key));
    return 1;
}

static int l_usb_kbd_tap(lua_State* L) {
    UsbKey key;
    arg_key(L, 1, &key);
    lua_pushboolean(L, usb_kbd_tap(key));
    return 1;
}

static int l_usb_kbd_release_all(lua_State* L) {
    usb_kbd_release_all();
    return 0;
}

// usb.kbdPending() -> integer: HID reports still waiting to be sent. 0 = everything has gone out.
static int l_usb_kbd_pending(lua_State* L) {
    lua_pushinteger(L, (lua_Integer)usb_kbd_pending());
    return 1;
}

// usb.kbdLeds() -> { num = bool, caps = bool, scroll = bool }: the host's keyboard LED state
static int l_usb_kbd_leds(lua_State* L) {
    uint8_t leds = usb_kbd_leds();
    lua_createtable(L, 0, 3);
    lua_pushboolean(L, (leds & 0x01) != 0);
    lua_setfield(L, -2, "num");
    lua_pushboolean(L, (leds & 0x02) != 0);
    lua_setfield(L, -2, "caps");
    lua_pushboolean(L, (leds & 0x04) != 0);
    lua_setfield(L, -2, "scroll");
    return 1;
}

// usb.consumer(usage) -> bool
// Taps a media/system key. usage = name ("volup" "voldown" "mute" "playpause" "next" "prev" "stop"
// "brightup" "brightdown" "home" "back" "search" "calculator" "mail" "browser" "eject") or a raw
// HID consumer usage number 1..1023.
static int l_usb_consumer(lua_State* L) {
    uint16_t usage;
    if (lua_type(L, 1) == LUA_TNUMBER) {
        lua_Integer v = lua_tointeger(L, 1);
        if (v < 1 || v > 0x3FF) return luaL_argerror(L, 1, "usage must be 1..1023");
        usage = (uint16_t)v;
    } else {
        const char* name = luaL_checkstring(L, 1);
        usage = usb_consumer_from_name(name);
        if (usage == 0) return luaL_argerror(L, 1, "unknown consumer key name");
    }
    lua_pushboolean(L, usb_consumer_tap(usage));
    return 1;
}

// usb.mouseMove(dx, dy [, wheel]) -> bool   relative movement, each clamped to -127..127 per call
static int l_usb_mouse_move(lua_State* L) {
    lua_Integer dx = luaL_checkinteger(L, 1);
    lua_Integer dy = luaL_checkinteger(L, 2);
    lua_Integer wheel = luaL_optinteger(L, 3, 0);
    lua_pushboolean(L, usb_mouse_move((int)dx, (int)dy, (int)wheel));
    return 1;
}

// usb.mousePress(btn) / usb.mouseRelease(btn) / usb.mouseClick(btn) -> bool
// btn = "left" | "right" | "middle" | "back" | "forward" (or a bit mask: 1 left, 2 right, 4 middle)
static int l_usb_mouse_press(lua_State* L) {
    lua_pushboolean(L, usb_mouse_press(arg_buttons(L, 1)));
    return 1;
}

static int l_usb_mouse_release(lua_State* L) {
    lua_pushboolean(L, usb_mouse_release(arg_buttons(L, 1)));
    return 1;
}

static int l_usb_mouse_click(lua_State* L) {
    lua_pushboolean(L, usb_mouse_click(arg_buttons(L, 1)));
    return 1;
}

static const luaL_Reg usb_lib[] = {
    {"begin", l_usb_begin},
    {"started", l_usb_started},
    {"connected", l_usb_connected},
    {"setLayout", l_usb_set_layout},
    {"getLayout", l_usb_get_layout},
    {"kbdWrite", l_usb_kbd_write},
    {"kbdPress", l_usb_kbd_press},
    {"kbdRelease", l_usb_kbd_release},
    {"kbdTap", l_usb_kbd_tap},
    {"kbdReleaseAll", l_usb_kbd_release_all},
    {"kbdPending", l_usb_kbd_pending},
    {"kbdLeds", l_usb_kbd_leds},
    {"consumer", l_usb_consumer},
    {"mouseMove", l_usb_mouse_move},
    {"mousePress", l_usb_mouse_press},
    {"mouseRelease", l_usb_mouse_release},
    {"mouseClick", l_usb_mouse_click},
    {NULL, NULL}
};

void register_usb_bindings(lua_State* L) {
    luaL_newlib(L, usb_lib);
    lua_setglobal(L, "usb");
}

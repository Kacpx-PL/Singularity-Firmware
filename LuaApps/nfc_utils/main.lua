-- NFC Utils: Scan, Dump, Write and Key Finder combined into one app, sharing one in-RAM key map.
--
-- Each screen lives in its own file (scan.lua / dump.lua / write.lua / keys.lua) in this app's
-- folder and is loaded on demand with storage.read()+load() - only one screen's code is ever in
-- memory at a time, and it's dropped (and garbage collected) when you go back to this menu.
-- keycrack.lua is a shared library (not a screen) that dump/write/keys all load when they need
-- to brute-force a card's keys.
--
-- This file holds the menu, the module loader, small shared UI helpers (theme, sound, text
-- screens, progress bars), the MIFARE Classic sector math, and the key map itself:
--
-- Key map: { [uid] = { [sector_index] = "12HEXCHARKEY" } }, kept only in RAM for as long as this
-- app is open ("this session"). Dump and Write both read from it automatically before falling
-- back to asking, and both add to it themselves whenever a block happens to read/write
-- successfully (default key included) - so just using the app on a card builds its key map,
-- without ever needing to "crack" it. Find Keys (and dump/write, when a card is completely
-- unknown) brute-force a .keys file against a card and feed what they find back into this map.
--
-- convert .keys files using the prodived python script : python3 keyconverter.py target_file.keys outputfile.bin
-- most complete key file - https://github.com/ikarus23/MifareClassicTool/tree/master/Mifare%20Classic%20Tool/app/src/main/assets/key-files
local BACKSPACE = 8

-- ---------------------------------------------------------------- theme

local THEME = {
    bg     = 0x0000,
    accent = 0x07FF, -- cyan
    good   = 0x07E0, -- green
    warn   = 0xFFE0, -- yellow
    bad    = 0xF800, -- red
    text   = 0xFFFF,
    dim    = 0x8410, -- grey
}

-- ---------------------------------------------------------------- sound
-- Short, purposeful cues only - nothing plays on plain navigation (list scrolling, typing).
-- Tones are queued and drip-fed from chime_tick() (called once per frame) so a two-note cue
-- doesn't get cut off by snd.tone()'s "a new tone replaces the previous one" rule.

local chime = nil -- { freqs, idx, dur, vol, next_at }

local function queue_chime(freqs, dur, vol)
    chime = { freqs = freqs, idx = 1, dur = dur, vol = vol or 0.45, next_at = 0 }
end

local function chime_tick()
    if not chime then return end
    if sys.millis() < chime.next_at then return end
    if chime.idx > #chime.freqs then
        chime = nil
        return
    end
    if snd then snd.tone(chime.freqs[chime.idx], chime.dur, chime.vol) end
    chime.next_at = sys.millis() + chime.dur + 15
    chime.idx = chime.idx + 1
end

local sfx = {
    card    = function() queue_chime({ 1760 }, 45, 0.3) end,           -- card detected
    confirm = function() queue_chime({ 880 }, 35, 0.25) end,           -- minor confirmation
    found   = function() queue_chime({ 2093 }, 55, 0.35) end,          -- key cracked
    ok      = function() queue_chime({ 1318, 1760 }, 70, 0.45) end,    -- job finished cleanly
    warn    = function() queue_chime({ 1318, 988 }, 70, 0.4) end,      -- finished, but with issues
    err     = function() queue_chime({ 330, 220 }, 110, 0.45) end,     -- failed / cancelled
}

-- ---------------------------------------------------------------- shared screen helpers

local function text_screen(title, lines, color)
    gfx.clearScreen()
    gfx.drawText(title, 6, 24, 2, color or THEME.accent)
    local y = 46
    for _, line in ipairs(lines) do
        gfx.drawText(line, 6, y, 1, THEME.text)
        y = y + 11
    end
end

-- A reusable progress bar: make_bar(x, y, w, h) -> { reset=fn, update=fn(label, done, total) }
local function make_bar(x, y, w, h)
    local fill, last_pct = 0, -1
    return {
        reset = function()
            fill, last_pct = 0, -1
            gfx.setColor(THEME.text)
            gfx.drawRect(x, y, w, h)
        end,
        update = function(label, done, total)
            total = math.max(total, 1)
            local pct = done * 100 // total
            if pct == last_pct then return end
            last_pct = pct
            gfx.setColor(THEME.bg)
            gfx.drawRectF(x - 4, y - 22, w + 8, 14)
            gfx.drawText(string.format("%s (%d%%)", label, pct), x - 4, y - 20, 1, THEME.text)
            local wfill = (w - 2) * done // total
            if wfill > fill then
                gfx.setColor(THEME.accent)
                gfx.drawRectF(x + 1 + fill, y + 1, wfill - fill, h - 2)
                fill = wfill
            end
        end,
    }
end

-- ---------------------------------------------------------------- MIFARE Classic sector math
-- Single source of truth for sector layout - keycrack.lua and every screen use these instead of
-- each working it out themselves.

-- sector_layout(total_blocks) -> array of { first, last, trailer }, one per sector.
-- 1K (64 blocks) and Mini (20 blocks) are uniform 4-block sectors; 4K (256 blocks) has 32
-- four-block sectors followed by 8 sixteen-block sectors.
local function sector_layout(total_blocks)
    local list = {}
    if total_blocks == 256 then
        for s = 0, 31 do
            local f = s * 4
            list[#list + 1] = { first = f, last = f + 3, trailer = f + 3 }
        end
        for s = 0, 7 do
            local f = 128 + s * 16
            list[#list + 1] = { first = f, last = f + 15, trailer = f + 15 }
        end
    else
        for f = 0, total_blocks - 1, 4 do
            local last = math.min(f + 3, total_blocks - 1)
            list[#list + 1] = { first = f, last = last, trailer = last }
        end
    end
    return list
end

-- Cheap sector count without building the array, for quick display (e.g. on the Scan screen).
local function sector_count(total_blocks)
    if total_blocks == 256 then return 40 end
    return math.ceil(total_blocks / 4)
end

local function sector_of(block, layout)
    for i, s in ipairs(layout) do
        if block >= s.first and block <= s.last then return i end
    end
    return nil
end

-- ---------------------------------------------------------------- key map (RAM, this session)

local keymap_data = {} -- [uid] = { [sector_index] = "12HEXCHARKEY" }

local function km_known_count(uid)
    local m = keymap_data[uid]
    if not m then return 0 end
    local n = 0
    for _ in pairs(m) do n = n + 1 end
    return n
end

local function km_snapshot(uid)
    local m = keymap_data[uid]
    if not m then return nil end
    local copy = {}
    for k, v in pairs(m) do copy[k] = v end
    return copy
end

local function km_note(uid, sector_idx, key)
    if not sector_idx or not key then return end
    local m = keymap_data[uid]
    if not m then
        m = {}
        keymap_data[uid] = m
    end
    m[sector_idx] = key
end

local function km_clear(uid)
    keymap_data[uid] = nil
end

local keymap = {
    known_count = km_known_count,
    snapshot = km_snapshot,
    note = km_note,
    clear = km_clear,
}

-- ---------------------------------------------------------------- menu + module loader

local MENU_ITEMS = {
    { label = "Scan card",  file = "scan.lua" },
    { label = "Dump card",  file = "dump.lua" },
    { label = "Write card", file = "write.lua" },
    { label = "Find keys",  file = "keys.lua" },
    { label = "Emulate card", file = "emulate.lua" },
}

local active = nil -- the currently loaded screen module, or nil when showing this menu
local ctx            -- forward-declared, built once show_menu/open_module exist
local show_menu

-- Loads any .lua file from this app's own folder and runs it, returning whatever it `return`s.
-- Used both for screens (assigned to `active` below) and for keycrack.lua, a plain library.
local function load_module(filename)
    local dir = sys.appDir()
    if not dir then return nil, "app folder unavailable (built-in app?)" end
    local src = storage.read(dir .. "/" .. filename)
    if not src then return nil, "missing " .. filename end
    local chunk, err = load(src, "@" .. filename)
    if not chunk then return nil, err end
    local ok, result = pcall(chunk)
    if not ok then return nil, result end
    return result
end

local function open_module(filename)
    local mod, err = load_module(filename)
    if not mod or not mod.on_key then
        text_screen("NFC Utils", {
            "Couldn't load " .. filename .. ":",
            tostring(err or "module returned nothing"),
            "",
            "BACKSPACE = menu",
        }, THEME.bad)
        active = {
            update = function() end,
            on_key = function(key) if key == BACKSPACE then show_menu() end end,
        }
        return
    end
    active = mod
    if active.open then active.open(ctx) end
end

show_menu = function()
    active = nil
    collectgarbage("collect") -- drop the previous screen's module before the next one loads
    gfx.clearScreen()
    gfx.drawText("NFC Utils", 10, 24, 2, THEME.accent)
    gfx.listClr()
    for _, item in ipairs(MENU_ITEMS) do gfx.listAddItem(item.label) end
    gfx.listDraw()
end

ctx = {
    theme = THEME,
    sfx = sfx,
    text_screen = text_screen,
    make_bar = make_bar,
    home = show_menu,
    load_lib = load_module,
    DEFAULT_KEY = "FFFFFFFFFFFF", -- what the firmware uses when no key is given (see nfc_service.cpp)
    sector_layout = sector_layout,
    sector_count = sector_count,
    sector_of = sector_of,
    keymap = keymap,
}

-- ---------------------------------------------------------------- app

show_menu()

function update()
    chime_tick()
    if active and active.update then active.update() end
end

function on_key(key)
    if active then
        active.on_key(key)
        return
    end
    local sel = gfx.listHandleKey(key)
    gfx.listDraw()
    if sel and sel >= 0 then
        sfx.confirm()
        open_module(MENU_ITEMS[sel + 1].file)
    end
end

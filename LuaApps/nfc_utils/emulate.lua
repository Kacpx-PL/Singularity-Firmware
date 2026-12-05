-- Emulate: presents a .bin dump (made by Dump Card) back out over NFC as a tag, so another
-- reader sees it as if the original card were there.
--
-- Only NTAG 2xx and the base "MIFARE Ultralight" type can be emulated - that's a limit of the
-- NFC chip's own library, not this app: it doesn't implement MIFARE Classic's key/crypto1
-- authentication on the emulation side, only the plain memory commands NTAG/Ultralight use. So
-- there's no key prompt here - if Dump Card could read a card without a key, this can emulate it.
--
-- A dump's filename (from Dump Card) already encodes its type and UID, e.g.
-- "NTAG_215_04A1B2C3D4E5F6.bin", so that's tried first and only asked about if it doesn't match
-- a type that can be emulated.
local M = {}
local ctx
local ENTER, BACKSPACE = 13, 8
local DUMP_DIR = "/singularity/dumps"

local TYPES = {
    "MIFARE Ultralight", "NTAG 203", "NTAG 210u", "NTAG 210",
    "NTAG 212", "NTAG 213", "NTAG 215", "NTAG 216",
}

local state = "browse"
local file_path, uid_guess, chosen_type, uid_value
local display_types = TYPES
local last_state_shown

-- "NTAG_215_04A1B2C3D4E5F6.bin" -> "NTAG 215", "04A1B2C3D4E5F6" (type, uid), either may be nil
local function guess_from_filename(path)
    local name = (path:match("([^/]+)$") or path):gsub("%.bin$", "")
    local parts = {}
    for p in name:gmatch("[^_]+") do parts[#parts + 1] = p end
    if #parts < 2 then return nil, nil end

    local last = parts[#parts]
    if not (last:match("^%x+$") and (#last == 8 or #last == 14)) then return nil, nil end

    local words = {}
    for i = 1, #parts - 1 do words[#words + 1] = parts[i] end
    return table.concat(words, " "), last
end

local function show_browse()
    if not storage_exists(DUMP_DIR) then
        state = "empty"
        ctx.text_screen("Emulate Card", { "No dumps found.", "", "Make one with Dump Card first.", DUMP_DIR, "", "BACKSPACE = menu" }, ctx.theme.warn)
        return
    end
    state = "browse"
    gfx.clearScreen()
    gfx.drawText("Emulate Card", 10, 24, 2, ctx.theme.accent)
    gfx.fileBrowserStart(DUMP_DIR, false, ".bin")
    gfx.fileBrowserDraw()
end

local function show_picktype()
    state = "picktype"
    display_types = {}
    if chosen_type then
        display_types[1] = chosen_type
        for _, t in ipairs(TYPES) do if t ~= chosen_type then display_types[#display_types + 1] = t end end
    else
        for _, t in ipairs(TYPES) do display_types[#display_types + 1] = t end
    end

    gfx.clearScreen()
    gfx.drawText("Emulate Card", 10, 24, 2, ctx.theme.accent)
    gfx.drawText(chosen_type and ("Guessed from filename: " .. chosen_type) or "Pick the card type:",
        10, 42, 1, ctx.theme.dim)
    gfx.listClr()
    for _, t in ipairs(display_types) do gfx.listAddItem(t) end
    gfx.listDraw()
end

local function ask_uid()
    state = "askuid"
    gfx.clearScreen()
    gfx.drawText("Emulate Card", 10, 24, 2, ctx.theme.accent)
    gfx.textInputStart(uid_guess and ("UID hex (Enter = " .. uid_guess .. "):") or "UID hex (4 or 7 bytes):", false)
    gfx.textInputDraw()
end

local function start_emulating()
    local needed = nfc.emulateMemSize(chosen_type)
    if not needed then
        state = "error"
        ctx.sfx.err()
        ctx.text_screen("Emulate Card", { "That type can't be emulated.", "", "BACKSPACE = menu" }, ctx.theme.bad)
        return
    end

    local size = storage_size(file_path) or 0
    local read_len = math.min(size, needed)
    local data = storage_read_bytes(file_path, 0, read_len) or ""
    local note = (size > needed) and string.format("File is %d bytes, using the first %d", size, needed) or ""

    local ok, err = nfc.emulateStart(chosen_type, uid_value, data)
    if not ok then
        state = "error"
        ctx.sfx.err()
        ctx.text_screen("Emulate Card", { "Couldn't start emulation:", tostring(err), "", "BACKSPACE = menu" }, ctx.theme.bad)
        return
    end

    state = "emulating"
    last_state_shown = nil
    ctx.text_screen("Emulating " .. chosen_type, {
        "UID: " .. uid_value, note, "",
        "Waiting for a reader...", "",
        "BACKSPACE = stop",
    })
end

function M.open(c)
    ctx = c
    if not nfc.available() then
        state = "nocap"
        ctx.text_screen("Emulate Card", { "No NFC cap detected.", "Needs the CC1101 + NFC cap.", "", "BACKSPACE = menu" }, ctx.theme.bad)
        return
    end
    show_browse()
end

function M.update()
    if state ~= "emulating" then return end
    -- The actual chip polling now happens straight from the firmware's native loop (it has to:
    -- a reader's Ready->Active->Halt cycle can finish in single-digit milliseconds, far tighter
    -- than this app's own update() cadence can guarantee). This only reads the state for the UI.
    local st = nfc.emulateState()
    if st == last_state_shown then return end
    local was_waiting = (last_state_shown == nil or last_state_shown == "off")
    last_state_shown = st

    local label, color = "Waiting for a reader...", ctx.theme.text
    if st == "halt" then
        label, color = "Reader walked away (halted)", ctx.theme.dim
    elseif st ~= "off" then
        label, color = "Reader connected (" .. st .. ")", ctx.theme.good
        if was_waiting then ctx.sfx.card() end
    end
    ctx.text_screen("Emulating " .. chosen_type, { "UID: " .. uid_value, "", label, "", "BACKSPACE = stop" }, color)
end

function M.on_key(key)
    if state == "nocap" or state == "empty" or state == "error" then
        if key == BACKSPACE then ctx.home() end

    elseif state == "browse" then
        local r = gfx.fileBrowserHandleKey(key)
        gfx.clearScreen()
        gfx.drawText("Emulate Card", 10, 24, 2, ctx.theme.accent)
        gfx.fileBrowserDraw()
        if r == 1 then
            file_path = gfx.fileBrowserGetSelectedPath()
            local tguess, uguess = guess_from_filename(file_path)
            uid_guess, chosen_type = uguess, nil
            if tguess then
                for _, t in ipairs(TYPES) do
                    if t:lower() == tguess:lower() then chosen_type = t break end
                end
            end
            show_picktype()
        elseif key == BACKSPACE then
            ctx.home()
        end

    elseif state == "picktype" then
        local sel = gfx.listHandleKey(key)
        gfx.listDraw()
        if sel and sel >= 0 then
            chosen_type = display_types[sel + 1]
            ask_uid()
        elseif key == BACKSPACE then
            show_browse()
        end

    elseif state == "askuid" then
        local r = gfx.textInputHandleKey(key)
        if r == 2 then show_picktype() return end
        gfx.textInputDraw()
        if r == 1 then
            local v = gfx.textInputGetVal()
            local hex_only = v:gsub(":", "")
            if v == "" and uid_guess then
                uid_value = uid_guess
                start_emulating()
            elseif hex_only:match("^%x+$") and (#hex_only == 8 or #hex_only == 14) then
                uid_value = v
                start_emulating()
            else
                ask_uid()
            end
        end

    elseif state == "emulating" then
        if key == BACKSPACE then
            nfc.emulateStop()
            ctx.home()
        end
    end
end

return M

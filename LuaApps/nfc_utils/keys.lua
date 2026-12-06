-- Find Keys: brute-forces a .bin key file against a card and adds whatever it finds to this
-- session's shared key map (the same map Dump and Write read from automatically). Useful when
-- you just want to work out a card's keys without committing to a dump or write yet, or want to
-- throw a bigger/different key file at a card than its default pass used.
--
-- Key file format: raw .bin, exactly 12 bytes per key, no separators, no comments - the output
-- of the converter script. Order matters: within a sector keys are tried in file order and it
-- stops at the first one that works, so put your most likely keys first. The file is streamed,
-- never loaded - see keycrack.lua. The five well-known defaults are always tried before it.
local M = {}
local ctx
local ENTER, BACKSPACE = 13, 8
local DUMP_DIR = "/singularity/dumps"
local FIND_TIMEOUT_MS = 6000
local DUMP_BLOCKS_PER_FRAME = 4

local state = "browse"
local keys_src, key_total, keys_path = nil, 0, nil
local card = nil
local layout = nil
local cracklib, cracker = nil, nil
local find_started = 0
local bar

local function ensure_cracklib()
    if not cracklib then cracklib = ctx.load_lib("keycrack.lua") end
    return cracklib
end

local function close_keys()
    if keys_src then keys_src:close() end
    keys_src, key_total = nil, 0
end

local function show_browse()
    close_keys()
    state = "browse"
    gfx.clearScreen()
    gfx.drawText("Find Keys", 10, 24, 2, ctx.theme.accent)
    gfx.drawText("Pick a .bin key file (SD card)", 10, 42, 1, ctx.theme.dim)
    gfx.fileBrowserStart("/", false, ".bin")
    gfx.fileBrowserDraw()
end

local function show_loaded()
    state = "loaded"
    local lines = {
        keys_path,
        key_total .. " keys, " .. (key_total * 12) .. " bytes",
        "",
        "ENTER = find a card",
        "BACKSPACE = pick another file",
    }
    ctx.text_screen("Find Keys", lines)
end

-- Opens the file as a stream and validates its size before a single card is touched: a .bin that
-- isn't a whole number of 12-byte records misaligns every key after the break.
local function load_keys(path)
    local cl = ensure_cracklib()
    close_keys()
    local src, err = cl.open_bin(path)
    if not src then
        ctx.text_screen("Find Keys", { "Can't use that file:", tostring(err), "", "BACKSPACE = back" }, ctx.theme.bad)
        state = "msg_browse"
        return
    end
    keys_src, key_total, keys_path = src, src:count(), path
    show_loaded()
end

local function start_finding()
    state = "finding"
    find_started = sys.millis()
    ctx.text_screen("Find Keys", { "Looking for a card...", "", "BACKSPACE = cancel" })
end

local function show_results(note_line)
    state = "results"
    local known = ctx.keymap.known_count(card.uid)
    local total = layout and #layout or 0
    local lines = { string.format("%d / %d sectors known", known, total) }
    if note_line then lines[#lines + 1] = note_line end
    lines[#lines + 1] = ""
    if known > 0 then lines[#lines + 1] = "ENTER = dump card with these keys" end
    lines[#lines + 1] = "BACKSPACE = menu"
    local color = ctx.theme.bad
    if known == total then color = ctx.theme.good
    elseif known > 0 then color = ctx.theme.warn end
    ctx.text_screen("Key results", lines, color)
end

local function begin_cracking()
    layout = ctx.sector_layout(card.blocks)
    local cl = ensure_cracklib()
    keys_src:reset()
    cracker = cl.new(ctx, card, cl.chain(cl.list_source(cl.PRIORITY_KEYS), keys_src),
        ctx.keymap.snapshot(card.uid))
    state = "cracking"
    gfx.clearScreen()
    gfx.drawText(card.type, 6, 24, 2, ctx.theme.accent)
    gfx.drawText("UID: " .. card.uid, 6, 46, 1, ctx.theme.text)
    bar = ctx.make_bar(10, 106, 220, 12)
    bar.reset()
end

local function on_card_found_for_crack()
    if not card.readable then
        nfc.stop()
        ctx.text_screen("Find Keys", { card.type .. " has no block memory.", "", "BACKSPACE = back" }, ctx.theme.bad)
        state = "msg_loaded"
        return
    end
    if not card.needs_key then
        nfc.stop()
        ctx.text_screen("Find Keys", { card.type .. " doesn't use keys.", "Nothing to crack here.", "", "BACKSPACE = back" }, ctx.theme.good)
        state = "msg_loaded"
        return
    end
    begin_cracking()
end

-- ---------------------------------------------------------------- keyed dump

local dump_cur, dump_to, dump_chunks, dump_bad, dump_fails = 0, 0, {}, 0, 0

local function finding_for_dump()
    state = "finding_dump"
    find_started = sys.millis()
    ctx.text_screen("Find Keys", { "Put the card back on the reader,", "then press ENTER.", "", "BACKSPACE = cancel" })
end

local function begin_keyed_dump()
    layout = ctx.sector_layout(card.blocks) -- recompute in case a different card ended up here
    dump_cur, dump_to, dump_chunks, dump_bad, dump_fails = 0, card.blocks - 1, {}, 0, 0
    state = "dumping"
    gfx.clearScreen()
    gfx.drawText(card.type, 6, 24, 2, ctx.theme.accent)
    gfx.drawText("UID: " .. card.uid, 6, 46, 1, ctx.theme.text)
    bar = ctx.make_bar(10, 106, 220, 12)
    bar.reset()
end

local function finish_keyed_dump()
    nfc.stop()
    local data = table.concat(dump_chunks)
    local base = card.type:gsub("[^%w]+", "_")
    local uid = card.uid:gsub(":", "")
    local name = base .. "_" .. uid .. "_keyed.bin"

    state = "msg_home"
    if not storage.writeBytes(DUMP_DIR .. "/" .. name, data) then
        ctx.sfx.err()
        ctx.text_screen("Dump failed", { "Could not write", name, "", "BACKSPACE = menu" }, ctx.theme.bad)
        return
    end

    local lines = { name, string.format("%d blocks, %d bytes", #dump_chunks, #data) }
    if dump_bad > 0 then
        lines[#lines + 1] = dump_bad .. " unreadable (no key for that sector)"
    end
    lines[#lines + 1] = ""
    lines[#lines + 1] = "BACKSPACE = menu"
    if dump_bad > 0 then ctx.sfx.warn() else ctx.sfx.ok() end
    ctx.text_screen("Dump saved", lines, dump_bad > 0 and ctx.theme.warn or ctx.theme.good)
end

local function keyed_dump_tick()
    local key_map = ctx.keymap.snapshot(card.uid)
    for _ = 1, DUMP_BLOCKS_PER_FRAME do
        if dump_cur > dump_to then
            finish_keyed_dump()
            return
        end
        local sidx = layout and ctx.sector_of(dump_cur, layout) or nil
        local found_key = sidx and key_map and key_map[sidx]
        local access = found_key and { key = found_key, keyType = "A" } or nil
        local data = nfc.read(dump_cur, access)
        if data then
            dump_chunks[#dump_chunks + 1] = data
            if sidx then ctx.keymap.note(card.uid, sidx, (access and access.key) or ctx.DEFAULT_KEY) end
            dump_cur = dump_cur + 1
            dump_fails = 0
        else
            dump_fails = dump_fails + 1
            if dump_fails >= 3 then
                if not nfc.scan(60) then
                    nfc.stop()
                    state = "msg_home"
                    ctx.sfx.err()
                    ctx.text_screen("Find Keys", { "Card removed - dump cancelled", "", "BACKSPACE = menu" }, ctx.theme.bad)
                    return
                end
                dump_chunks[#dump_chunks + 1] = string.rep("\0", card.unit)
                dump_bad = dump_bad + 1
                dump_cur = dump_cur + 1
                dump_fails = 0
            end
        end
    end
    bar.update(string.format("Block %d / %d", dump_cur, dump_to), dump_cur, dump_to + 1)
end

-- ---------------------------------------------------------------- module entry points

function M.open(c)
    ctx = c
    show_browse()
end

function M.close()
    close_keys()
end

function M.update()
    if state == "finding" then
        local c2, err = nfc.scan(150)
        if err then
            nfc.stop()
            ctx.sfx.err()
            ctx.text_screen("Find Keys", { err, "", "BACKSPACE = back" }, ctx.theme.bad)
            state = "msg_loaded"
        elseif c2 then
            card = c2
            ctx.sfx.card()
            on_card_found_for_crack()
        elseif sys.millis() - find_started > FIND_TIMEOUT_MS then
            ctx.text_screen("Find Keys", { "No card found.", "", "ENTER = try again", "BACKSPACE = back" })
            state = "msg_loaded_retry"
        end

    elseif state == "cracking" then
        local status = cracker:tick(function(sidx, key)
            ctx.sfx.found()
            ctx.keymap.note(card.uid, sidx, key)
        end)
        if status == "done" then
            nfc.stop()
            show_results()
        elseif status == "removed" then
            nfc.stop()
            show_results("Card removed - stopped early")
        else
            local si, stotal, ki, ktotal = cracker:progress()
            bar.update(string.format("Sector %d/%d  key %d/%d", si, stotal, ki, math.max(ktotal, 1)), ki, ktotal)
        end

    elseif state == "finding_dump" then
        local c2, err = nfc.scan(150)
        if err then
            nfc.stop()
            ctx.sfx.err()
            ctx.text_screen("Find Keys", { err, "", "BACKSPACE = menu" }, ctx.theme.bad)
            state = "msg_home"
        elseif c2 then
            card = c2
            ctx.sfx.card()
            begin_keyed_dump()
        elseif sys.millis() - find_started > FIND_TIMEOUT_MS then
            ctx.text_screen("Find Keys", { "No card found.", "", "ENTER = try again", "BACKSPACE = menu" })
            state = "msg_home_retry"
        end

    elseif state == "dumping" then
        keyed_dump_tick()
    end
end

function M.on_key(key)
    if state == "browse" then
        local r = gfx.fileBrowserHandleKey(key)
        gfx.clearScreen()
        gfx.drawText("Find Keys", 10, 24, 2, ctx.theme.accent)
        gfx.drawText("Pick a .bin key file (SD card)", 10, 42, 1, ctx.theme.dim)
        gfx.fileBrowserDraw()
        if r == 1 then
            load_keys(gfx.fileBrowserGetSelectedPath())
        elseif key == BACKSPACE then
            close_keys()
            ctx.home()
        end

    elseif state == "msg_browse" then
        if key == BACKSPACE then show_browse() end

    elseif state == "loaded" then
        if key == ENTER then start_finding()
        elseif key == BACKSPACE then show_browse() end

    elseif state == "finding" then
        if key == BACKSPACE then nfc.stop() show_loaded() end

    elseif state == "msg_loaded" then
        if key == BACKSPACE then show_loaded() end

    elseif state == "msg_loaded_retry" then
        if key == ENTER then start_finding()
        elseif key == BACKSPACE then show_loaded() end

    elseif state == "cracking" then
        if key == BACKSPACE then
            nfc.stop()
            show_results("Cancelled - stopped early")
        end

    elseif state == "results" then
        local known = ctx.keymap.known_count(card.uid)
        if key == ENTER and known > 0 then
            finding_for_dump()
        elseif key == BACKSPACE then
            close_keys()
            ctx.home()
        end

    elseif state == "finding_dump" then
        if key == BACKSPACE then nfc.stop() show_results() end

    elseif state == "msg_home" then
        if key == BACKSPACE then close_keys() ctx.home() end

    elseif state == "msg_home_retry" then
        if key == ENTER then finding_for_dump()
        elseif key == BACKSPACE then close_keys() ctx.home() end

    elseif state == "dumping" then
        if key == BACKSPACE then
            nfc.stop()
            ctx.sfx.err()
            state = "msg_home"
            ctx.text_screen("Find Keys", { "Cancelled", "", "BACKSPACE = menu" }, ctx.theme.bad)
        end
    end
end

return M

-- Write: writes a .bin file (e.g. made by Dump Card) onto a card.
--
-- Key handling matches Dump: known keys for this card's UID (from this session) are used
-- automatically; a completely unknown MIFARE Classic card gets offered a brute-force pass
-- first. Every block that verifies successfully (default key included) feeds the key for its
-- sector back into the shared key map.
--
-- The key file is streamed while cracking (see keycrack.lua), not loaded, so a list of any size
-- works in the same RAM. When the crack is over, or the screen is left, the stream is closed.
--
-- Safe by design: protected blocks (block 0, MIFARE sector trailers, NTAG config/lock pages)
-- are SKIPPED, and every other block is read back and verified after writing. A full dump can
-- therefore be written back without touching keys, access bits or lock bytes.
local M = {}
local ctx
local ENTER, BACKSPACE = 13, 8
local DUMP_DIR = "/singularity/dumps"
local BLOCKS_PER_FRAME = 2
local FIND_TIMEOUT_MS = 6000
local MAX_FILE = 8192

local state = "browse"
local file_name, data = nil, nil
local start_default, start_block = 0, 0
local card = nil
local layout, key_map, opts = nil, nil, nil
local nblocks, idx, written, skipped, failed, fails = 0, 0, 0, 0, 0, 0
local find_started = 0
local bar
local cracklib, keys_src, cracker = nil, nil, nil

local function parse_uint(s)
    if s:match("^%d+$") then return tonumber(s) end
    return nil
end

local function ensure_cracklib()
    if not cracklib then cracklib = ctx.load_lib("keycrack.lua") end
    return cracklib
end

local function close_keys()
    if keys_src then keys_src:close() end
    keys_src = nil
end

local function access_for_block(block)
    local sidx = layout and ctx.sector_of(block, layout) or nil
    if key_map then
        local key = sidx and key_map[sidx]
        if key then return { key = key, keyType = "A" }, sidx end
        return nil, sidx
    end
    return opts, sidx
end

local function show_browse()
    if not storage.exists(DUMP_DIR) then
        state = "empty"
        ctx.text_screen("Write Card", { "No dumps found.", "", "Make one with Dump Card first.", DUMP_DIR, "", "BACKSPACE = menu" }, ctx.theme.warn)
        return
    end
    state = "browse"
    gfx.clearScreen()
    gfx.fileBrowserStart(DUMP_DIR, false, ".bin")
    gfx.fileBrowserDraw()
end

local function note(title, lines, color)
    state = "msg"
    local all = {}
    for _, l in ipairs(lines) do all[#all + 1] = l end
    all[#all + 1] = ""
    all[#all + 1] = "Press ENTER"
    ctx.text_screen(title, all, color)
end

local function ask_input(new_state, prompt)
    state = new_state
    gfx.clearScreen()
    gfx.drawText("Write Card", 10, 24, 2, ctx.theme.accent)
    gfx.textInputStart(prompt, false)
    gfx.textInputDraw()
end

local function show_ready(extra)
    state = "ready"
    local lines = {
        file_name,
        string.format("%d bytes, first byte -> block %d", #data, start_block),
        "",
        "Put the card on the reader,",
        "then press ENTER.",
    }
    if extra then
        lines[#lines + 1] = ""
        for _, l in ipairs(extra) do lines[#lines + 1] = l end
    end
    lines[#lines + 1] = "BACKSPACE = back"
    ctx.text_screen("Write Card", lines)
end

local function show_confirm()
    state = "confirm"
    ctx.text_screen("Write this card?", {
        card.type,
        "UID: " .. card.uid,
        string.format("%d blocks -> block %d to %d", nblocks, start_block, start_block + nblocks - 1),
        "Protected blocks are skipped.", "",
        "ENTER = write",
        "BACKSPACE = cancel",
    }, ctx.theme.warn)
end

local function abort(message)
    nfc.stop()
    state = "msg"
    ctx.sfx.err()
    ctx.text_screen("Write Card", { message, "", "Press ENTER" }, ctx.theme.bad)
end

local function start_finding()
    state = "finding"
    find_started = sys.millis()
    ctx.text_screen("Write Card", { "Looking for a card...", "", "BACKSPACE = cancel" })
end

local function begin_writing()
    idx, written, skipped, failed, fails = 0, 0, 0, 0, 0
    state = "writing"
    gfx.clearScreen()
    gfx.drawText(card.type, 6, 24, 2, ctx.theme.warn)
    gfx.drawText("UID: " .. card.uid, 6, 46, 1, ctx.theme.text)
    gfx.drawText(string.format("Blocks %d - %d", start_block, start_block + nblocks - 1), 6, 58, 1, ctx.theme.text)
    bar = ctx.make_bar(10, 106, 220, 12)
    bar.reset()
end

local function finish()
    nfc.stop()
    state = "msg"
    local lines = {
        card.type .. "  " .. card.uid, "",
        "Written:  " .. written .. " (verified)",
        "Skipped:  " .. skipped .. " (protected)",
        "Failed:   " .. failed,
    }
    if failed > 0 then
        lines[#lines + 1] = ""
        lines[#lines + 1] = "Failed blocks: no key known, or card moved"
    end
    lines[#lines + 1] = ""
    lines[#lines + 1] = "Press ENTER"
    if failed > 0 then ctx.sfx.warn() else ctx.sfx.ok() end
    ctx.text_screen(failed > 0 and "Done, with errors" or "Done", lines, failed > 0 and ctx.theme.warn or ctx.theme.good)
end

-- ---------------------------------------------------------------- building a key map in place

local function show_keychoice()
    state = "keychoice"
    ctx.text_screen("Write Card", {
        card.type .. " needs a key.",
        "No keys known yet for this card.",
        "",
        "ENTER = brute-force a .bin key file",
        "BACKSPACE = use one key for the card",
    })
end

local function start_pick_keys()
    state = "pickkeys"
    gfx.clearScreen()
    gfx.drawText("Write Card", 10, 24, 2, ctx.theme.accent)
    gfx.drawText("Pick a .bin key file (SD card)", 10, 42, 1, ctx.theme.dim)
    gfx.fileBrowserStart("/", false, ".bin")
    gfx.fileBrowserDraw()
end

local function begin_cracking()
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

-- Opens the key file as a stream and validates its size before any card work: a .bin that isn't
-- a whole number of 12-byte records misaligns every key after the break.
local function load_keys_and_crack(path)
    local cl = ensure_cracklib()
    close_keys()
    local src, err = cl.open_bin(path)
    if not src then
        show_keychoice()
        ctx.text_screen("Write Card", { "Can't use that file:", tostring(err), "", "BACKSPACE = back" }, ctx.theme.bad)
        state = "keychoice_msg"
        return
    end
    keys_src = src
    begin_cracking()
end

local function use_key_map_now()
    key_map = ctx.keymap.snapshot(card.uid)
    opts = nil
    show_confirm()
end

local function on_card_found()
    key_map, layout, opts = nil, nil, nil
    if not card.readable then
        nfc.stop()
        show_ready({ card.type .. " can't be written here" })
        return
    end
    if #data % card.unit ~= 0 then
        nfc.stop()
        show_ready({ "File size must be a multiple of", card.unit .. " bytes for " .. card.type })
        return
    end
    nblocks = #data // card.unit
    if start_block + nblocks > card.blocks then
        nfc.stop()
        show_ready({
            string.format("Doesn't fit: needs blocks %d-%d,", start_block, start_block + nblocks - 1),
            "this card has " .. card.blocks .. " blocks",
        })
        return
    end

    if not card.needs_key then
        show_confirm()
        return
    end

    layout = ctx.sector_layout(card.blocks)
    if ctx.keymap.known_count(card.uid) > 0 then
        use_key_map_now()
    else
        show_keychoice()
    end
end

local function write_some()
    for _ = 1, BLOCKS_PER_FRAME do
        if idx >= nblocks then
            finish()
            return
        end

        local block = start_block + idx
        local chunk = data:sub(idx * card.unit + 1, (idx + 1) * card.unit)
        local access, sidx = access_for_block(block)
        local ok, err = nfc.write(block, chunk, access)
        if ok then
            written = written + 1
            if sidx then
                local used_key = (access and access.key) or ctx.DEFAULT_KEY
                ctx.keymap.note(card.uid, sidx, used_key)
            end
            idx = idx + 1
            fails = 0
        elseif string.find(err, "protected", 1, true) or string.find(err, "outside the user area", 1, true) then
            skipped = skipped + 1
            idx = idx + 1
        elseif string.find(err, "authentication", 1, true) then
            failed = failed + 1
            idx = idx + 1
        else
            fails = fails + 1
            if fails >= 3 then
                if not nfc.scan(60) then
                    abort("Card removed - write stopped")
                    return
                end
                failed = failed + 1
                idx = idx + 1
                fails = 0
            end
        end
    end
    bar.update(string.format("Block %d / %d", idx, nblocks), idx, nblocks)
end

local function pick_file(path)
    local size = storage.size(path)
    if not size or size == 0 then
        note("Write Card", { "That file is empty." }, ctx.theme.bad)
        return
    end
    if size > MAX_FILE then
        note("Write Card", { "File too big (max 8 KB)." }, ctx.theme.bad)
        return
    end
    data = storage.readBytes(path, 0, size)
    if not data or #data ~= size then
        note("Write Card", { "Could not read the file." }, ctx.theme.bad)
        return
    end
    file_name = path:match("([^/]+)$") or path
    start_default = tonumber(file_name:match("_b(%d+)%.bin$")) or 0
    ask_input("start", "Start block (Enter = " .. start_default .. "):")
end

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
            abort(err)
        elseif c2 then
            card = c2
            ctx.sfx.card()
            on_card_found()
        elseif sys.millis() - find_started > FIND_TIMEOUT_MS then
            show_ready({ "No card found." })
        end

    elseif state == "cracking" then
        local status = cracker:tick(function(sidx, key)
            ctx.sfx.found()
            ctx.keymap.note(card.uid, sidx, key)
        end)
        if status == "done" then
            close_keys()
            use_key_map_now()
        elseif status == "removed" then
            close_keys()
            nfc.stop()
            abort("Card removed while finding keys")
        else
            local si, stotal, ki, ktotal = cracker:progress()
            bar.update(string.format("Sector %d/%d  key %d/%d", si, stotal, ki, math.max(ktotal, 1)), ki, ktotal)
        end

    elseif state == "writing" then
        write_some()
    end
end

function M.on_key(key)
    if state == "browse" then
        local r = gfx.fileBrowserHandleKey(key)
        gfx.clearScreen()
        gfx.fileBrowserDraw()
        if r == 1 then
            pick_file(gfx.fileBrowserGetSelectedPath())
        elseif key == BACKSPACE then
            -- Assumes BACKSPACE is otherwise unused by the browser (only ENTER is documented);
            -- if it turns out to double as "go up a folder" on your build, drop this branch.
            close_keys()
            ctx.home()
        end

    elseif state == "empty" then
        if key == BACKSPACE then ctx.home() end

    elseif state == "start" then
        local r = gfx.textInputHandleKey(key)
        if r == 2 then show_browse() return end
        gfx.textInputDraw()
        if r == 1 then
            local v = gfx.textInputGetVal()
            local n = parse_uint(v)
            if v ~= "" and not n then
                ask_input("start", "Whole number please:")
            else
                start_block = n or start_default
                show_ready()
            end
        end

    elseif state == "keychoice" then
        if key == ENTER then
            start_pick_keys()
        elseif key == BACKSPACE then
            key_map = nil
            ask_input("key", "Key A hex (Enter = default):")
        end

    elseif state == "keychoice_msg" then
        if key == BACKSPACE then show_keychoice() end

    elseif state == "pickkeys" then
        local r = gfx.fileBrowserHandleKey(key)
        gfx.clearScreen()
        gfx.drawText("Write Card", 10, 24, 2, ctx.theme.accent)
        gfx.drawText("Pick a .bin key file (SD card)", 10, 42, 1, ctx.theme.dim)
        gfx.fileBrowserDraw()
        if r == 1 then
            load_keys_and_crack(gfx.fileBrowserGetSelectedPath())
        elseif key == BACKSPACE then
            close_keys()
            show_keychoice()
        end

    elseif state == "cracking" then
        if key == BACKSPACE then
            nfc.stop()
            close_keys()
            local known = ctx.keymap.snapshot(card.uid)
            if known and next(known) then
                use_key_map_now()
            else
                show_ready({ "Cancelled - no keys found yet" })
            end
        end

    elseif state == "key" then
        local r = gfx.textInputHandleKey(key)
        if r == 2 then nfc.stop() show_ready() return end
        gfx.textInputDraw()
        if r == 1 then
            local v = gfx.textInputGetVal()
            if v == "" then
                opts = nil
                show_confirm()
            elseif v:match("^%x%x%x%x%x%x%x%x%x%x%x%x$") then
                opts = { key = v }
                show_confirm()
            else
                ask_input("key", "Need 12 hex digits:")
            end
        end

    elseif state == "ready" then
        if key == ENTER then start_finding()
        elseif key == BACKSPACE then show_browse() end

    elseif state == "finding" then
        if key == BACKSPACE then nfc.stop() show_ready() end

    elseif state == "confirm" then
        if key == ENTER then begin_writing()
        elseif key == BACKSPACE then nfc.stop() show_ready() end

    elseif state == "writing" then
        if key == BACKSPACE then abort("Cancelled - the card is partly written") end

    elseif state == "msg" then
        if key == ENTER then show_browse() end
    end
end

return M

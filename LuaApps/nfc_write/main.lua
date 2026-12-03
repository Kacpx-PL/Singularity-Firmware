-- NFC Write: writes a .bin file (for example one made by NFC Dump) to a card.
--
-- You choose the file and the card block where the first byte of the file goes (files made by NFC
-- Dump with a block range remember theirs in the name, "..._b4.bin" = starts at block 4).
-- Nothing is written until you confirm, and one confirmation = one card.
--
-- Safe by design: protected blocks (block 0, MIFARE Classic sector trailers, NTAG config/lock
-- pages) are SKIPPED, and every other block is read back and verified after writing. A full
-- dump can therefore be written back without touching keys, access bits or lock bytes.
-- MIFARE Classic sectors need Key A: Enter at the key prompt = the default key FFFFFFFFFFFF.

local DUMP_DIR = "/singularity/dumps"
local BLOCKS_PER_FRAME = 2
local FIND_TIMEOUT_MS = 6000
local MAX_FILE = 8192
local ENTER, BACKSPACE = 13, 8

local GREEN, WHITE, RED, YELLOW = 0x07E0, 0xFFFF, 0xF800, 0xFFE0
local BAR_X, BAR_Y, BAR_W, BAR_H = 10, 106, 220, 12

local state = "browse"
local file_name, data = nil, nil
local start_default, start_block = 0, 0
local card, opts = nil, nil
local nblocks, idx, written, skipped, failed, fails = 0, 0, 0, 0, 0, 0
local find_started, bar_fill, last_pct = 0, 0, -1

-- ---------------------------------------------------------------- helpers

local function text_screen(title, lines, color)
    gfx.clearScreen()
    gfx.drawText(title, 6, 24, 2, color or GREEN)
    local y = 48
    for _, line in ipairs(lines) do
        gfx.drawText(line, 6, y, 1, WHITE)
        y = y + 11
    end
end

local function parse_uint(s)
    if s:match("^%d+$") then return tonumber(s) end
    return nil
end

local function bar_reset()
    bar_fill, last_pct = 0, -1
    gfx.setColor(WHITE)
    gfx.drawRect(BAR_X, BAR_Y, BAR_W, BAR_H)
end

local function draw_progress()
    local pct = idx * 100 // nblocks
    if pct == last_pct then return end
    last_pct = pct

    gfx.setColor(0x0000)
    gfx.drawRectF(6, 84, 228, 12)
    gfx.drawText(string.format("Block %d / %d  (%d%%)", idx, nblocks, pct), 10, 86, 1, WHITE)

    local w = (BAR_W - 2) * idx // nblocks
    if w > bar_fill then
        gfx.setColor(GREEN)
        gfx.drawRectF(BAR_X + 1 + bar_fill, BAR_Y + 1, w - bar_fill, BAR_H - 2)
        bar_fill = w
    end
end

-- ---------------------------------------------------------------- screens

local function show_browse()
    if not storage_exists(DUMP_DIR) then
        state = "empty"
        text_screen("NFC Write", { "No dumps found.", "", "Make one with NFC Dump first.", DUMP_DIR }, YELLOW)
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
    text_screen(title, all, color)
end

local function ask_input(new_state, prompt)
    state = new_state
    gfx.clearScreen()
    gfx.drawText("NFC Write", 10, 24, 2, GREEN)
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
    text_screen("NFC Write", lines, WHITE)
end

local function show_confirm()
    state = "confirm"
    text_screen("Write this card?", {
        card.type,
        "UID: " .. card.uid,
        string.format("%d blocks -> block %d to %d", nblocks, start_block, start_block + nblocks - 1),
        "Protected blocks are skipped.",
        "",
        "ENTER = write",
        "BACKSPACE = cancel",
    }, YELLOW)
end

local function abort(message)
    nfc.stop()
    state = "msg"
    text_screen("NFC Write", { message, "", "Press ENTER" }, RED)
end

local function start_finding()
    state = "finding"
    find_started = sys.millis()
    text_screen("NFC Write", { "Looking for a card...", "", "BACKSPACE = cancel" }, WHITE)
end

local function begin_writing()
    idx, written, skipped, failed, fails = 0, 0, 0, 0, 0
    state = "writing"
    text_screen(card.type, {
        "UID: " .. card.uid,
        string.format("Blocks %d - %d", start_block, start_block + nblocks - 1),
    }, YELLOW)
    bar_reset()
end

local function finish()
    nfc.stop()
    state = "msg"
    local lines = {
        card.type .. "  " .. card.uid,
        "",
        "Written:  " .. written .. " (verified)",
        "Skipped:  " .. skipped .. " (protected)",
        "Failed:   " .. failed,
    }
    if failed > 0 then
        lines[#lines + 1] = ""
        lines[#lines + 1] = "Failed blocks: wrong key or card moved"
    end
    lines[#lines + 1] = ""
    lines[#lines + 1] = "Press ENTER"
    text_screen(failed > 0 and "Done, with errors" or "Done", lines, failed > 0 and YELLOW or GREEN)
end

local function on_card_found()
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
    if card.needs_key then
        ask_input("key", "Key A hex (Enter = default):")
    else
        opts = nil
        show_confirm()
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
        local ok, err = nfc.write(block, chunk, opts)
        if ok then
            written = written + 1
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
                -- Still there? If so this block failed, otherwise the card was removed.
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
    draw_progress()
end

local function pick_file(path)
    local size = storage_size(path)
    if not size or size == 0 then
        note("NFC Write", { "That file is empty." }, RED)
        return
    end
    if size > MAX_FILE then
        note("NFC Write", { "File too big (max 8 KB)." }, RED)
        return
    end
    data = storage_read_bytes(path, 0, size)
    if not data or #data ~= size then
        note("NFC Write", { "Could not read the file." }, RED)
        return
    end
    file_name = path:match("([^/]+)$") or path
    start_default = tonumber(file_name:match("_b(%d+)%.bin$")) or 0
    ask_input("start", "Start block (Enter = " .. start_default .. "):")
end

-- ---------------------------------------------------------------- app

show_browse()

function update()
    if state == "finding" then
        local c, err = nfc.scan(150)
        if err then
            abort(err)
        elseif c then
            card = c
            on_card_found()
        elseif sys.millis() - find_started > FIND_TIMEOUT_MS then
            show_ready({ "No card found." })
        end
    elseif state == "writing" then
        write_some()
    end
end

function on_key(key)
    if state == "browse" then
        local r = gfx.fileBrowserHandleKey(key)
        gfx.clearScreen()
        gfx.fileBrowserDraw()
        if r == 1 then
            pick_file(gfx.fileBrowserGetSelectedPath())
        end

    elseif state == "start" then
        local r = gfx.textInputHandleKey(key)
        if r == 2 then
            show_browse()
            return
        end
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

    elseif state == "key" then
        local r = gfx.textInputHandleKey(key)
        if r == 2 then
            nfc.stop()
            show_ready()
            return
        end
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
        if key == ENTER then
            start_finding()
        elseif key == BACKSPACE then
            show_browse()
        end

    elseif state == "finding" then
        if key == BACKSPACE then
            nfc.stop()
            show_ready()
        end

    elseif state == "confirm" then
        if key == ENTER then
            begin_writing()
        elseif key == BACKSPACE then
            nfc.stop()
            show_ready()
        end

    elseif state == "writing" then
        if key == BACKSPACE then
            abort("Cancelled - the card is partly written")
        end

    elseif state == "msg" then
        if key == ENTER then
            show_browse()
        end
    end
end

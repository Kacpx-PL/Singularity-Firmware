-- NFC Dump: reads a card (the whole card or a block range) into a .bin file.
--
-- Nothing is read until you press ENTER, and one ENTER = one dump. After a dump the app waits for
-- ENTER again, so a card left on the reader is never dumped twice by accident.
--
-- The file holds the blocks back to back, starting at the first block you dumped (MIFARE Classic:
-- 16 bytes per block, NTAG/Ultralight: 4 bytes per page). Blocks that can't be read (wrong key) are
-- stored as zeros so the file offsets still map to block numbers.
-- Files: /singularity/dumps/<type>_<uid>[_b<first block>].bin
-- MIFARE Classic sectors need Key A: Enter at the key prompt = the default key FFFFFFFFFFFF.

local DUMP_DIR = "/singularity/dumps"
local BLOCKS_PER_FRAME = 4
local FIND_TIMEOUT_MS = 6000
local ENTER, BACKSPACE = 13, 8

local GREEN, WHITE, RED, YELLOW = 0x07E0, 0xFFFF, 0xF800, 0xFFE0
local BAR_X, BAR_Y, BAR_W, BAR_H = 10, 106, 220, 12

local state = "menu"
local mode = "full"                  -- "full" | "range"
local range_from, range_count = nil, nil
local card, opts = nil, nil          -- opts = { key = "..." } for MIFARE Classic
local from, to, cur = 0, 0, 0
local chunks, bad, fails = {}, 0, 0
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

-- Draws only the newly filled part of the bar and the percentage text.
local function draw_progress()
    local total = to - from + 1
    local done = cur - from
    local pct = done * 100 // total
    if pct == last_pct then return end
    last_pct = pct

    gfx.setColor(0x0000)
    gfx.drawRectF(6, 84, 228, 12)
    gfx.drawText(string.format("Block %d / %d  (%d%%)", cur, to, pct), 10, 86, 1, WHITE)

    local w = (BAR_W - 2) * done // total
    if w > bar_fill then
        gfx.setColor(GREEN)
        gfx.drawRectF(BAR_X + 1 + bar_fill, BAR_Y + 1, w - bar_fill, BAR_H - 2)
        bar_fill = w
    end
end

-- ---------------------------------------------------------------- screens

local function show_menu()
    state = "menu"
    gfx.clearScreen()
    gfx.drawText("NFC Dump", 10, 24, 2, GREEN)
    gfx.listClr()
    gfx.listAddItem("Dump whole card")
    gfx.listAddItem("Dump block range")
    gfx.listDraw()
end

local function ask_input(new_state, prompt)
    state = new_state
    gfx.clearScreen()
    gfx.drawText("NFC Dump", 10, 24, 2, GREEN)
    gfx.textInputStart(prompt, false)
    gfx.textInputDraw()
end

local function show_ready(message)
    state = "ready"
    local what = "Whole card"
    if mode == "range" then
        what = "Blocks from " .. (range_from or 0)
        what = what .. (range_count and (", " .. range_count .. " blocks") or " to the end")
    end
    text_screen("NFC Dump", {
        what,
        "",
        "Put the card on the reader,",
        "then press ENTER.",
        "",
        message or "",
        "",
        "BACKSPACE = back",
    }, WHITE)
end

local function abort(message)
    nfc.stop()
    state = "done"
    text_screen("NFC Dump", { message, "", "ENTER = try again", "BACKSPACE = menu" }, RED)
end

local function start_finding()
    state = "finding"
    find_started = sys.millis()
    text_screen("NFC Dump", { "Looking for a card...", "", "BACKSPACE = cancel" }, WHITE)
end

local function begin_reading()
    local last = card.blocks - 1
    from = (mode == "range" and range_from) or 0
    if from > last then
        nfc.stop()
        show_ready("Card only has blocks 0-" .. last)
        return
    end
    to = last
    if mode == "range" and range_count then
        to = math.min(from + range_count - 1, last)
    end

    cur, chunks, bad, fails = from, {}, 0, 0
    state = "reading"
    text_screen(card.type, {
        "UID: " .. card.uid,
        string.format("Blocks %d - %d", from, to),
    }, GREEN)
    bar_reset()
end

local function finish()
    nfc.stop()
    local data = table.concat(chunks)
    local base = card.type:gsub("[^%w]+", "_")
    local uid = card.uid:gsub(":", "")
    local name = base .. "_" .. uid .. (from > 0 and ("_b" .. from) or "") .. ".bin"

    state = "done"
    if not storage_write_bytes(DUMP_DIR .. "/" .. name, data) then
        text_screen("Save failed", { "Could not write", name, "", "ENTER = try again", "BACKSPACE = menu" }, RED)
        return
    end

    local lines = { name, string.format("%d blocks, %d bytes", #chunks, #data) }
    if bad > 0 then
        lines[#lines + 1] = bad .. " unreadable, stored as zeros"
        lines[#lines + 1] = "(wrong key?)"
    end
    lines[#lines + 1] = ""
    lines[#lines + 1] = "ENTER = dump another card"
    lines[#lines + 1] = "BACKSPACE = menu"
    text_screen("Dump saved", lines, bad > 0 and YELLOW or GREEN)
end

local function on_card_found()
    if not card.readable then
        nfc.stop()
        show_ready(card.type .. " has no block memory")
        return
    end
    if card.needs_key then
        ask_input("key", "Key A hex (Enter = default):")
    else
        opts = nil
        begin_reading()
    end
end

local function read_some()
    for _ = 1, BLOCKS_PER_FRAME do
        if cur > to then
            finish()
            return
        end

        local data, err = nfc.read(cur, opts)
        if data then
            chunks[#chunks + 1] = data
            cur = cur + 1
            fails = 0
        elseif err and string.find(err, "authentication", 1, true) then
            chunks[#chunks + 1] = string.rep("\0", card.unit)   -- wrong key for this sector
            bad = bad + 1
            cur = cur + 1
            fails = 0
        else
            fails = fails + 1
            if fails >= 3 then
                -- Still there? If so this block is just unreadable, otherwise the card was removed.
                if not nfc.scan(60) then
                    abort("Card removed - dump cancelled")
                    return
                end
                chunks[#chunks + 1] = string.rep("\0", card.unit)
                bad = bad + 1
                cur = cur + 1
                fails = 0
            end
        end
    end
    draw_progress()
end

-- ---------------------------------------------------------------- app

show_menu()

function update()
    if state == "finding" then
        local c, err = nfc.scan(150)
        if err then
            abort(err)
        elseif c then
            card = c
            on_card_found()
        elseif sys.millis() - find_started > FIND_TIMEOUT_MS then
            show_ready("No card found.")
        end
    elseif state == "reading" then
        read_some()
    end
end

function on_key(key)
    if state == "menu" then
        local sel = gfx.listHandleKey(key)
        gfx.listDraw()
        if sel == 0 then
            mode, range_from, range_count = "full", nil, nil
            show_ready()
        elseif sel == 1 then
            mode, range_from, range_count = "range", nil, nil
            ask_input("range_from", "First block (Enter = 0):")
        end

    elseif state == "range_from" or state == "range_count" then
        local r = gfx.textInputHandleKey(key)
        if r == 2 then
            show_menu()
            return
        end
        gfx.textInputDraw()
        if r == 1 then
            local v = gfx.textInputGetVal()
            local n = parse_uint(v)
            if v ~= "" and not n then
                ask_input(state, "Whole number please:")
            elseif state == "range_from" then
                range_from = n or 0
                ask_input("range_count", "Block count (Enter = to the end):")
            else
                range_count = (n and n > 0) and n or nil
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
                begin_reading()
            elseif v:match("^%x%x%x%x%x%x%x%x%x%x%x%x$") then
                opts = { key = v }
                begin_reading()
            else
                ask_input("key", "Need 12 hex digits:")
            end
        end

    elseif state == "ready" then
        if key == ENTER then
            start_finding()
        elseif key == BACKSPACE then
            show_menu()
        end

    elseif state == "finding" then
        if key == BACKSPACE then
            nfc.stop()
            show_ready()
        end

    elseif state == "reading" then
        if key == BACKSPACE then
            abort("Cancelled")
        end

    elseif state == "done" then
        if key == ENTER then
            start_finding()
        elseif key == BACKSPACE then
            show_menu()
        end
    end
end

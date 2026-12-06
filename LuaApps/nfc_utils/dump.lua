-- Dump: reads a card (whole card or a block range) into a .bin file.
--
-- Key handling is automatic: if this session already knows any keys for the card's UID (from a
-- previous Dump/Write/Find Keys on it), they're used without asking. If the card is completely
-- unknown, you're asked whether to brute-force a .bin key file against it first - and either
-- way, every block that reads successfully (default key included) feeds the key for its sector
-- back into the shared key map, so cards only need a key worked out once per session.
--
-- The key file is streamed while cracking (see keycrack.lua), not loaded, so a list of any size
-- works in the same RAM. When the crack is over the stream is closed again.
--
-- Nothing is read until you press ENTER, and one ENTER = one dump. The file holds the blocks
-- back to back, starting at the first block dumped (16 bytes/block for MIFARE Classic, 4
-- bytes/page for NTAG/Ultralight). Unreadable blocks (no key known for that sector) are stored
-- as zeros so file offsets still map to block numbers.
-- Files: /singularity/dumps/<type>_<uid>[_b<first block>].bin
local M = {}
local ctx
local ENTER, BACKSPACE = 13, 8
local DUMP_DIR = "/singularity/dumps"
local BLOCKS_PER_FRAME = 4
local FIND_TIMEOUT_MS = 6000

local state = "menu"
local mode, range_from, range_count = "full", nil, nil
local card = nil
local layout, key_map, opts = nil, nil, nil -- layout+key_map used for MIFARE Classic; opts is the manual single-key fallback
local from, to, cur = 0, 0, 0
local chunks, bad, fails = {}, 0, 0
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

-- Which access table to use for a given block, and which sector it's in (for recording a
-- passively-learned key once the read succeeds). key_map wins when set; opts is the manual
-- single-key fallback (nil opts = the firmware's own default key).
local function access_for_block(block)
    local sidx = layout and ctx.sector_of(block, layout) or nil
    if key_map then
        local key = sidx and key_map[sidx]
        if key then return { key = key, keyType = "A" }, sidx end
        return nil, sidx
    end
    return opts, sidx
end

local function show_menu()
    state = "menu"
    gfx.clearScreen()
    gfx.drawText("Dump Card", 10, 24, 2, ctx.theme.accent)
    gfx.listClr()
    gfx.listAddItem("Dump whole card")
    gfx.listAddItem("Dump block range")
    gfx.listDraw()
end

local function ask_input(new_state, prompt)
    state = new_state
    gfx.clearScreen()
    gfx.drawText("Dump Card", 10, 24, 2, ctx.theme.accent)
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
    ctx.text_screen("Dump Card", {
        what, "",
        "Put the card on the reader,",
        "then press ENTER.", "",
        message or "", "",
        "BACKSPACE = back",
    })
end

local function abort(message)
    nfc.stop()
    state = "done"
    ctx.sfx.err()
    ctx.text_screen("Dump Card", { message, "", "ENTER = try again", "BACKSPACE = menu" }, ctx.theme.bad)
end

local function start_finding()
    state = "finding"
    find_started = sys.millis()
    ctx.text_screen("Dump Card", { "Looking for a card...", "", "BACKSPACE = cancel" })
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
    gfx.clearScreen()
    gfx.drawText(card.type, 6, 24, 2, ctx.theme.good)
    gfx.drawText("UID: " .. card.uid, 6, 46, 1, ctx.theme.text)
    gfx.drawText(string.format("Blocks %d - %d", from, to), 6, 58, 1, ctx.theme.text)
    bar = ctx.make_bar(10, 106, 220, 12)
    bar.reset()
end

local function finish()
    nfc.stop()
    local data = table.concat(chunks)
    local base = card.type:gsub("[^%w]+", "_")
    local uid = card.uid:gsub(":", "")
    local name = base .. "_" .. uid .. (from > 0 and ("_b" .. from) or "") .. ".bin"

    state = "done"
    if not storage.writeBytes(DUMP_DIR .. "/" .. name, data) then
        ctx.sfx.err()
        ctx.text_screen("Save failed", { "Could not write", name, "", "ENTER = try again", "BACKSPACE = menu" }, ctx.theme.bad)
        return
    end

    local lines = { name, string.format("%d blocks, %d bytes", #chunks, #data) }
    if bad > 0 then
        lines[#lines + 1] = bad .. " unreadable, stored as zeros"
        lines[#lines + 1] = "(no key known for that sector)"
    end
    lines[#lines + 1] = ""
    lines[#lines + 1] = "ENTER = dump another card"
    lines[#lines + 1] = "BACKSPACE = menu"
    if bad > 0 then ctx.sfx.warn() else ctx.sfx.ok() end
    ctx.text_screen("Dump saved", lines, bad > 0 and ctx.theme.warn or ctx.theme.good)
end

-- ---------------------------------------------------------------- building a key map in place

local function show_keychoice()
    state = "keychoice"
    ctx.text_screen("Dump Card", {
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
    gfx.drawText("Dump Card", 10, 24, 2, ctx.theme.accent)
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
        ctx.text_screen("Dump Card", { "Can't use that file:", tostring(err), "", "BACKSPACE = back" }, ctx.theme.bad)
        state = "keychoice_msg"
        return
    end
    keys_src = src
    begin_cracking()
end

local function use_key_map_now()
    key_map = ctx.keymap.snapshot(card.uid)
    opts = nil
    begin_reading()
end

local function on_card_found()
    key_map, layout, opts = nil, nil, nil
    if not card.readable then
        nfc.stop()
        show_ready(card.type .. " has no block memory")
        return
    end
    if not card.needs_key then
        begin_reading()
        return
    end

    layout = ctx.sector_layout(card.blocks)
    if ctx.keymap.known_count(card.uid) > 0 then
        use_key_map_now()
    else
        show_keychoice()
    end
end

local function read_some()
    for _ = 1, BLOCKS_PER_FRAME do
        if cur > to then
            finish()
            return
        end

        local access, sidx = access_for_block(cur)
        local data, err = nfc.read(cur, access)
        if data then
            chunks[#chunks + 1] = data
            if sidx then
                local used_key = (access and access.key) or ctx.DEFAULT_KEY
                ctx.keymap.note(card.uid, sidx, used_key)
            end
            cur = cur + 1
            fails = 0
        elseif err and string.find(err, "authentication", 1, true) then
            chunks[#chunks + 1] = string.rep("\0", card.unit)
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
    bar.update(string.format("Block %d / %d", cur, to), cur - from, to - from + 1)
end

function M.open(c)
    ctx = c
    show_menu()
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
            show_ready("No card found.")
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

    elseif state == "reading" then
        read_some()
    end
end

function M.on_key(key)
    if state == "menu" then
        local sel = gfx.listHandleKey(key)
        gfx.listDraw()
        if sel == 0 then
            mode, range_from, range_count = "full", nil, nil
            show_ready()
        elseif sel == 1 then
            mode, range_from, range_count = "range", nil, nil
            ask_input("range_from", "First block (Enter = 0):")
        elseif key == BACKSPACE then
            ctx.home()
        end

    elseif state == "range_from" or state == "range_count" then
        local r = gfx.textInputHandleKey(key)
        if r == 2 then show_menu() return end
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
        gfx.drawText("Dump Card", 10, 24, 2, ctx.theme.accent)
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
                use_key_map_now() -- keep whatever was found and dump with that
            else
                show_ready("Cancelled - no keys found yet")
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
                begin_reading()
            elseif v:match("^%x%x%x%x%x%x%x%x%x%x%x%x$") then
                opts = { key = v }
                begin_reading()
            else
                ask_input("key", "Need 12 hex digits:")
            end
        end

    elseif state == "ready" then
        if key == ENTER then start_finding()
        elseif key == BACKSPACE then show_menu() end

    elseif state == "finding" then
        if key == BACKSPACE then nfc.stop() show_ready() end

    elseif state == "reading" then
        if key == BACKSPACE then abort("Cancelled") end

    elseif state == "done" then
        if key == ENTER then start_finding()
        elseif key == BACKSPACE then show_menu() end
    end
end

return M

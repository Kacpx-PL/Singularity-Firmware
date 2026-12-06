-- Scan: shows whatever card is sitting on the reader, live.
local M = {}
local ctx
local BACKSPACE = 8
local HOLD_MS = 400 -- keep showing a card this long after a single missed poll

local shown, last_seen = nil, 0

local function show(key, lines, color)
    if shown == key then return end
    shown = key
    ctx.text_screen("Scan Card", lines, color)
end

local function waiting()
    show("wait", { "Hold a card on the reader..." })
end

function M.open(c)
    ctx = c
    shown, last_seen = nil, 0
    if not nfc.available() then
        show("nocap", { "No NFC cap detected.", "Needs the CC1101 + NFC cap.", "", "BACKSPACE = menu" }, ctx.theme.bad)
        return
    end
    waiting()
end

function M.update()
    if shown == "nocap" then return end

    local card, err = nfc.scan() -- one short poll per frame, see nfc.scan docs
    if err then
        show("err:" .. err, { "NFC error", err, "", "BACKSPACE = menu" }, ctx.theme.bad)
        return
    end

    if not card then
        -- ride out a single missed poll instead of flashing back to "waiting"
        if shown and shown:sub(1, 5) == "card:" and sys.millis() - last_seen < HOLD_MS then return end
        waiting()
        return
    end

    local is_new = shown ~= ("card:" .. card.uid)
    last_seen = sys.millis()

    local lines = {
        card.type,
        "UID:  " .. card.uid,
        string.format("ATQA %04X   SAK %02X", card.atqa, card.sak),
        "Memory: " .. card.user_size .. " / " .. card.total_size .. " bytes",
        "ISO14443-4: " .. (card.iso14443_4 and "yes" or "no"),
    }
    if not card.readable then
        lines[#lines + 1] = "No block memory on this card"
    elseif card.needs_key then
        local known = ctx.keymap.known_count(card.uid)
        local total = ctx.sector_count(card.blocks)
        lines[#lines + 1] = string.format("Keys known: %d / %d sectors", known, total)
    else
        lines[#lines + 1] = "No key needed"
    end
    if not card.identified then
        lines[#lines + 1] = "(type is only a guess from SAK)"
    end

    show("card:" .. card.uid, lines, ctx.theme.good)
    if is_new then ctx.sfx.card() end
end

function M.on_key(key)
    if key == BACKSPACE then
        nfc.stop()
        ctx.home()
    end
end

return M

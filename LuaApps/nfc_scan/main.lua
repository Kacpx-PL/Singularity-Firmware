-- NFC card scanner for the CC1101 + NFC cap.
-- Hold a card on the cap: shows its type and UID. Closing the app (ESC) turns the RF field off.

local GREEN = 0x07E0
local WHITE = 0xFFFF
local GREY  = 0x8410
local RED   = 0xF800

local shown = nil   -- what is on screen right now, so we only redraw when it changes
local last_seen = 0 -- when a card was last reported
local HOLD_MS = 400 -- keep showing a card this long after a missed poll

local function show(key, lines, color)
    if shown == key then return end
    shown = key
    gfx.clearScreen()
    local y = 28
    for i, line in ipairs(lines) do
        gfx.drawText(line, 6, y, 1, (i == 1) and (color or GREEN) or WHITE)
        y = y + 14
    end
end

local function waiting()
    show("wait", { "NFC Scan", "", "Hold a card on the cap..." }, WHITE)
end

if not nfc.available() then
    show("nocap", { "No NFC cap detected", "", "Needs the CC1101 + NFC cap." }, RED)
    return
end

waiting()

function update()
    -- Blocks ~60 ms per call when no card is there (see nfc.scan docs).
    local card, err = nfc.scan()

    if err then
        show("err:" .. err, { "NFC error", "", err }, RED)
        return
    end

    if not card then
        -- ride out a single missed poll instead of flashing back to the waiting screen
        if shown and string.sub(shown, 1, 5) == "card:" and sys.millis() - last_seen < HOLD_MS then
            return
        end
        waiting()
        return
    end

    last_seen = sys.millis()

    local lines = {
        card.type,
        "",
        "UID:  " .. card.uid,
        string.format("ATQA: %04X   SAK: %02X", card.atqa, card.sak),
        "Memory: " .. card.user_size .. " / " .. card.total_size .. " bytes",
        "ISO14443-4: " .. (card.iso14443_4 and "yes" or "no"),
    }
    if not card.identified then
        lines[#lines + 1] = ""
        lines[#lines + 1] = "(type is only a guess from SAK)"
    end
    show("card:" .. card.uid, lines, GREEN)
end

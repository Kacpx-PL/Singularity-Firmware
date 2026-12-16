-- USB Keyboard: the Cardputer becomes a keyboard for whatever it's plugged into.
-- Everything you type is sent to the host. Opt switches the host layout (US / Polish).
--
-- usb.begin() re-enumerates the device: the PC will see it unplug and plug back in as a
-- keyboard, and the USB serial console goes away until the next reboot.

local WHITE, GREEN, GREY, YELLOW, RED = 0xFFFF, 0x07E0, 0x7BEF, 0xFFE0, 0xF800

local started = usb.begin()
local sent = 0
local last_state = ""

local function render()
    local connected = started and usb.connected()
    local leds = usb.kbdLeds()
    local layout = usb.getLayout()

    -- only redraw when something changed
    local state = tostring(started) .. tostring(connected) .. layout
        .. tostring(leds.caps) .. tostring(leds.num) .. sent
    if state == last_state then return end
    last_state = state

    gfx.clearScreen()
    gfx.drawText("USB Keyboard", 10, 28, 2, WHITE)

    if not started then
        gfx.drawText("USB start failed", 10, 62, 2, RED)
        return
    end

    if connected then
        gfx.drawText("Connected", 10, 62, 2, GREEN)
    else
        gfx.drawText("Waiting for host", 10, 62, 2, YELLOW)
    end

    gfx.drawText("Layout: " .. string.upper(layout) .. "   (Opt to switch)", 10, 90, 1, GREY)
    gfx.drawText("Caps: " .. (leds.caps and "ON " or "off")
        .. "  Num: " .. (leds.num and "ON " or "off"), 10, 102, 1, GREY)
    gfx.drawText("Typed: " .. sent, 10, 114, 1, GREY)
end

function on_key(key)
    if key == 1 then   -- Opt
        usb.setLayout(usb.getLayout() == "us" and "pl" or "us")
        return
    end
    if key > 0 and key < 128 and usb.kbdTap(key) then
        sent = sent + 1
    end
end

function update()
    render()
end

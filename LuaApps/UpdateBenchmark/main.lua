local WHITE = 0xFFFF

local updates = 0
local started_at = sys.millis()
local mode = 0
local rows = {}

math.randomseed(sys.millis())

local function reset()
    updates = 0
    started_at = sys.millis()
    for y = 0, 134 do
        rows[y] = math.random(0, 65535)
    end
end

local function apply_mode()
    gfx.setFramebuffer(mode == 1 or mode == 2)
end

reset()
apply_mode()

local function draw_overlay(elapsed)
    gfx.drawText("UPDATE BENCHMARK", 10, 20, 2, WHITE)
    gfx.drawText("Mode: " .. (mode == 0 and "DIRECT RANDOM" or
                            mode == 1 and "FRAMEBUFFER RANDOM" or "FRAMEBUFFER WATERFALL"),
                 10, 45, 1, WHITE)
    gfx.drawText("Updates: " .. tostring(updates), 10, 65, 2, WHITE)
    gfx.drawText("Elapsed: " .. tostring(elapsed) .. " ms", 10, 92, 1, WHITE)
    if elapsed > 0 then
        gfx.drawText(string.format("Rate: %.1f Hz", updates * 1000 / elapsed),
                     10, 112, 2, WHITE)
    end
    gfx.drawText("R = change mode", 10, 128, 1, WHITE)
end

function on_key(key)
    if key == 114 or key == 82 then
        mode = (mode + 1) % 3
        reset()
        apply_mode()
    end
end

function update()
    local elapsed = sys.millis() - started_at
    updates = updates + 1

    if mode == 0 or mode == 1 then
        gfx.setColor(math.random(0, 65535))
        gfx.drawRectF(0, 0, 240, 135)
    else
        for y = 134, 1, -1 do
            rows[y] = rows[y - 1]
        end
        rows[0] = math.random(0, 65535)
        for y = 0, 134 do
            gfx.setColor(rows[y])
            gfx.drawRectF(0, y, 240, 1)
        end
    end

    draw_overlay(elapsed)
end

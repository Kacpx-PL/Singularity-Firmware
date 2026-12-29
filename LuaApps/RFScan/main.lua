local GREEN = 0x07E0
local WHITE = 0xFFFF
local GREY  = 0x8410
local RED   = 0xF800

local bands = {
    { key = "315", label = "315 MHz", low = 300, high = 348 },
    { key = "433", label = "433 MHz", low = 387, high = 464 },
    { key = "868/915", label = "868/915 MHz", low = 779, high = 928 },
}

local PLOT_LEFT = 8
local PLOT_RIGHT = 232
local PLOT_TOP = 66
local PLOT_BOTTOM = 107
local PLOT_WIDTH = PLOT_RIGHT - PLOT_LEFT + 1
local SAMPLES_PER_PIXEL = 2
local MIN_STEP_HZ = 400
local MIN_SCAN_SPAN_HZ = 150000

local selected = 1
local scanning = false
local traces = { {}, {}, {} }
local last_samples = {}
local windows = {}

for index, band in ipairs(bands) do
    local low_hz = band.low * 1000000
    local high_hz = band.high * 1000000
    windows[index] = {
        center_hz = (low_hz + high_hz) / 2,
        span_hz = high_hz - low_hz,
    }
end

local function scan_bounds(index)
    local band = bands[index]
    local window = windows[index]
    local low_hz = band.low * 1000000
    local high_hz = band.high * 1000000
    local start_hz = math.floor(window.center_hz - window.span_hz / 2)
    local end_hz = start_hz + window.span_hz

    if start_hz < low_hz then
        end_hz = end_hz + low_hz - start_hz
        start_hz = low_hz
    end
    if end_hz > high_hz then
        start_hz = start_hz - (end_hz - high_hz)
        end_hz = high_hz
    end
    return math.floor(start_hz), math.floor(end_hz)
end

local function scan_step(index)
    local start_hz, end_hz = scan_bounds(index)
    local max_intervals = PLOT_WIDTH * SAMPLES_PER_PIXEL - 1
    return math.max(MIN_STEP_HZ, math.ceil((end_hz - start_hz) / max_intervals))
end

local function clamp_center(index)
    local band = bands[index]
    local window = windows[index]
    local half_span = window.span_hz / 2
    window.center_hz = math.max(band.low * 1000000 + half_span,
                                math.min(band.high * 1000000 - half_span,
                                         window.center_hz))
end

local function draw_scan_status()
    gfx.drawText(scanning and "SCANNING" or "STOPPED", 180, 22, 1, scanning and GREEN or GREY)
end

local function sample_y(rssi)
    rssi = math.max(-110, math.min(-30, rssi))
    return PLOT_BOTTOM - math.floor((rssi + 110) * (PLOT_BOTTOM - PLOT_TOP) / 80)
end

local function draw_band_trace(trace)
    gfx.setColor(GREEN)
    for column = 1, PLOT_WIDTH do
        local y = trace[column]
        if y then
            local x = PLOT_LEFT + column - 1
            if trace[column + 1] then
                gfx.drawLine(x, y, x + 1, trace[column + 1])
            elseif not trace[column - 1] then
                gfx.drawLine(x, y, x, y)
            end
        end
    end
    gfx.setColor(WHITE)
end

local function update_plot_column(trace, column)
    local clear_first = math.max(1, column - 1)
    local clear_last = math.min(PLOT_WIDTH, column + 1)
    local clear_x = PLOT_LEFT + clear_first - 1
    local clear_width = clear_last - clear_first + 1

    gfx.setColor(0x0000)
    gfx.drawRectF(clear_x, PLOT_TOP, clear_width, PLOT_BOTTOM - PLOT_TOP + 1)
    gfx.setColor(GREY)
    gfx.drawLine(clear_x, PLOT_BOTTOM, clear_x + clear_width - 1, PLOT_BOTTOM)

    gfx.setColor(GREEN)
    local first_edge = math.max(1, column - 2)
    local last_edge = math.min(PLOT_WIDTH - 1, column + 1)
    for edge = first_edge, last_edge do
        if trace[edge] and trace[edge + 1] then
            gfx.drawLine(PLOT_LEFT + edge - 1, trace[edge],
                         PLOT_LEFT + edge, trace[edge + 1])
        end
    end
    for point = clear_first, clear_last do
        if trace[point] and not trace[point - 1] and not trace[point + 1] then
            local x = PLOT_LEFT + point - 1
            gfx.drawLine(x, trace[point], x, trace[point])
        end
    end
    gfx.setColor(WHITE)
end

local function draw_screen()
    local band = bands[selected]
    local start_hz, end_hz = scan_bounds(selected)
    gfx.clearScreen()
    gfx.drawText("RF RSSI Scan", 4, 22, 1, GREEN)
    draw_scan_status()
    gfx.drawText(string.format("%s %.3f-%.3f MHz", band.key,
                 start_hz / 1000000, end_hz / 1000000), 4, 37, 1, WHITE)
    local sample = last_samples[selected]
    if sample then
        gfx.drawText(string.format("%.3f MHz  %0.1f dBm",
                     sample.frequency_hz / 1000000, sample.rssi_dbm), 4, 52, 1, WHITE)
    else
        gfx.drawText("No samples yet", 4, 52, 1, GREY)
    end
    if sample then
        gfx.drawText(sample.index .. "/" .. sample.count, 180, 52, 1, GREY)
    end
    gfx.drawText("W/S: zoom   A/D: pan", 4, 115, 1, GREY)
    gfx.drawText("B: band   SPACE: start/stop", 4, 127, 1, GREY)
    gfx.setColor(GREY)
    gfx.drawLine(PLOT_LEFT, PLOT_BOTTOM, PLOT_RIGHT, PLOT_BOTTOM)
    draw_band_trace(traces[selected])
end

local function start_scan()
    local start_hz, end_hz = scan_bounds(selected)
    local ok, err = rf.start(bands[selected].key, scan_step(selected), 8,
                             start_hz, end_hz)
    if not ok then
        scanning = false
        gfx.clearScreen()
        gfx.drawText("RF scan error", 4, 25, 1, RED)
        gfx.drawText(err or "Could not start RF scan", 4, 43, 1, WHITE)
        gfx.drawText("Press SPACE to retry", 4, 65, 1, GREY)
        return
    end
    scanning = true
    draw_screen()
end

local function adjust_window(action)
    local band = bands[selected]
    local window = windows[selected]
    local full_span_hz = (band.high - band.low) * 1000000
    local previous_center = window.center_hz
    local previous_span = window.span_hz

    if action == "in" then
        window.span_hz = math.max(MIN_SCAN_SPAN_HZ, math.floor(window.span_hz / 2))
    elseif action == "out" then
        window.span_hz = math.min(full_span_hz, window.span_hz * 2)
    else
        window.center_hz = window.center_hz + window.span_hz * 0.25 * action
    end
    clamp_center(selected)

    if previous_center == window.center_hz and previous_span == window.span_hz then
        return
    end

    traces[selected] = {}
    last_samples[selected] = nil
    if scanning then
        start_scan()
    else
        draw_screen()
    end
end

if not rf.available() then
    gfx.clearScreen()
    gfx.drawText("No CC1101 cap detected", 4, 28, 1, RED)
    gfx.drawText("Attach the Cap CC1101", 4, 46, 1, WHITE)
    return
end

draw_screen()

function on_key(key)
    if key == 32 then
        if scanning then
            rf.stop()
            scanning = false
            draw_scan_status()
        else
            start_scan()
        end
    elseif key == 98 or key == 66 then
        if scanning then
            rf.stop()
            scanning = false
        end
        selected = selected % #bands + 1
        draw_screen()
    elseif key == 119 or key == 87 then
        adjust_window("in")
    elseif key == 115 or key == 83 then
        adjust_window("out")
    elseif key == 97 or key == 65 then
        adjust_window(-1)
    elseif key == 100 or key == 68 then
        adjust_window(1)
    end
end

function update()
    if not scanning then return end

    local sample, err = rf.poll()
    if err then
        rf.stop()
        scanning = false
        gfx.clearScreen()
        gfx.drawText("RF scan error", 4, 25, 1, RED)
        gfx.drawText(err, 4, 43, 1, WHITE)
        return
    end
    if not sample then return end

    local column = 1 + math.floor((sample.index - 1) * (PLOT_WIDTH - 1) /
                                  math.max(sample.count - 1, 1))
    local trace = traces[selected]
    trace[column] = sample_y(sample.rssi_dbm)
    last_samples[selected] = sample
    update_plot_column(trace, column)
    gfx.drawText(string.format("%.3f MHz  %0.1f dBm", sample.frequency_hz / 1000000, sample.rssi_dbm),
                 4, 52, 1, WHITE)
    gfx.drawText(sample.index .. "/" .. sample.count, 180, 52, 1, GREY)
end

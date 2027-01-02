# Apps

See individual README files under each app for instructions and/or documentation.

For file structure see `sd_files`.

# Lua API Reference

Every app has access to these global namespaces (`gfx`, `wifi`, `ble`, `espnow`, `http`, `ir`, `i2c`, `snd`, `rf`, `nfc`, `sys`, `gpio`, `cnfig`). No `require`/`import` needed — they are all registered directly into the Lua environment at startup.

## App Lifecycle

Every app can define these two optional functions:

```lua
function on_key(key)
    -- called when a key is pressed while this app is active
    -- the key is an integer (standard ASCII code in decimal)
end

function update()
    -- called once per frame while this app is active
end
```

Any top-level code outside these functions runs once, immediately, when the app is opened.

### Display (gfx)

```lua
gfx.drawText("Hello", 10, 40, 2, 0xFFFF)     -- text, x, y, size (default 2), color (optional, default white)
gfx.clearScreen()                             -- clears the app's drawing area (leaves the status bar intact)
gfx.setFramebuffer(true)                      -- optional off-screen frame: false returns to direct drawing
gfx.setColor(0x07E0)                          -- set the draw color (RGB565 !!NOT HEX!!) used by shape functions below
gfx.drawRect(x, y, w, h)
gfx.drawRectF(x, y, w, h)                    -- full/filled rectangle
gfx.drawLine(x0, y0, x1, y1)
gfx.drawTri(x0, y0, x1, y1, x2, y2)
gfx.drawTriF(x0, y0, x1, y1, x2, y2)         -- full/filled triangle
gfx.drawCircle(x, y, radius)
gfx.drawCircleF(x, y, radius)                -- full/filled circle
gfx.drawStatusBar()                          -- force a status bar redraw
```

### Input & System

```
sys.keyPressed(key)                          -- checks for a pressed key (use an ASCII to decimal converter)
sys.millis()                                 -- returns ms since boot
sys.serialPrint("debug message")              -- prints to the USB serial console
local imuData = sys.getImu()                  -- gets current IMU sensor reading
sys.appDir()                                  -- this app's own folder, e.g. "/singularity/apps/weather" (nil for built-in apps)
sys.sleep()                                   -- screen off + sleep, any key wakes it (see below)
sys.sleep("`")                                -- only the ` key wakes it (ESC without Fn)
sys.sleep("esc")                              -- only Fn + ` wakes it (ESC with Fn)
```
Keys register as **numbers**, not characters compare against the numeric code, e.g. `if key == 8 then` for backspace, not `if key == '\b' then`.

**Sleep:** `sys.sleep([wake])` takes `"any"` (default), `` "`" `` or `"esc"`. The sleep starts after the current `update()` / `on_key()` / top-level code returns, and the app carries on where it left off after waking up (RAM and Lua state are kept). The key that wakes the device is swallowed, it is not passed to `on_key()`. The USB serial connection drops while asleep. A minimal sleep app:

```lua
gfx.clearScreen()
gfx.drawText("Zzz...", 10, 40, 2)
sys.sleep("esc")   -- Fn + ` to wake
```

The device also sleeps by itself after a period without key presses (see `cnfig.setSleepTimeout` below). An open app uses its own, longer timeout (`app_sleep_minutes`, default 30 min), and an app can override it for the duration of its run:

```lua
sys.setSleepTimeout(0)     -- never auto-sleep while this app runs (e.g. an IR/ESP-NOW listener)
sys.setSleepTimeout(60)    -- sleep after 60 idle minutes instead
sys.setSleepTimeout(nil)   -- back to the configured value
local m = sys.getSleepTimeout()   -- the timeout in force right now (0 = never)
```

The override is dropped automatically when the app closes. `sys.sleep()` always works, whatever the timeouts are.

After waking, the USB serial port is re-enumerated, so a serial monitor may need to reconnect.

### Time (NTP)

The Lua environment has no `os` library, so use these instead. The clock is run by the firmware: it syncs over NTP by itself the first time Wi-Fi connects (and shows in the status bar), so apps only read the time.

```lua
sys.ntpSynced()                              -- true once the NTP server has answered
local t = sys.time()                         -- local time table, or nil if the clock was never set
local e = sys.epoch()                        -- seconds since 1970 (UTC), or nil if the clock was never set
```

- `sys.time()` returns `year, month, day, hour, min, sec, wday, yday`. `wday` is 1 for Sunday.
- `sys.time()` / `sys.epoch()` return nil until the clock holds a date from 2024 or later, so check for nil (e.g. no Wi-Fi yet on first boot).
- The timezone is set with `cnfig.setTimezone(tz)`, which persists to `config.lua` (default `"UTC0"`). It takes a POSIX TZ string, and the sign is inverted from what you'd expect: `"UTC0"` is UTC, `"CET-1CEST,M3.5.0,M10.5.0/3"` is Central Europe with daylight saving, `"EST5EDT,M3.2.0,M11.1.0"` is US Eastern.

```lua
function update()
    local t = sys.time()
    if t then
        gfx.drawText(string.format("%02d:%02d:%02d", t.hour, t.min, t.sec), 10, 40)
    end
end
```

### Storage (SD card)

```lua
local content = storage.read("/singularity/system/config.lua")  -- returns nil if file doesn't exist
storage.write("/path/to/file.txt", "Hello World!")
storage.exists("/path/to/file")
storage.writeBytes("/path/file.bin", data [, append]) -- binary-safe write (NUL bytes ok), true = append
storage.readBytes("/path/file.bin", offset, length)  -- binary-safe read, 1..8192 bytes, string or nil
storage.size("/path/file.bin")                        -- size in bytes, nil if missing
storage.append("/path/to/file.txt", "more text")       -- append text
storage.delete("/path/to/file")                        -- delete a file or recursively delete a folder
storage.list("/singularity/apps")                      -- names in a directory
storage.isDir("/singularity/apps/Weather")             -- true for a directory
storage.mkdir("/singularity/apps/NewFolder")           -- create a directory and parents
storage.copy("/singularity/apps/A", "/singularity/apps/B") -- recursively copy a file or folder
storage.move("/singularity/apps/A", "/singularity/apps/B") -- rename or move a file/folder
```

Every app has its own folder, and `sys.appDir()` tells you where it is. Where an app lives depends on how the user organised their SD card (apps can sit inside folders), so never hardcode the path; build it from `sys.appDir()`. Writing to a path whose folders don't exist yet creates them.

```lua
local dir = sys.appDir()
local saved = storage.read(dir .. "/city.txt")     -- nil on the first launch
storage.write(dir .. "/city.txt", "Berlin")
storage.write(dir .. "/saves/slot1.txt", "...")    -- creates /saves automatically
```

### WiFi

```lua
wifi.connect(ssid, password)     -- blocking (hangs system, deprecated), returns true/false
wifi.connected()
wifi.getIP()
wifi.getSSID()                  -- from currently connected network
wifi.getRssi()
wifi.disconnect()

wifi.addNetwork(ssid, password) -- saves to the known-networks list
wifi.remNetwork(index)
wifi.getNetworkCount()
wifi.getNetworkSSID(index)

wifi.setAutoconnect(true)       -- true/false
wifi.getAutoconnect()
```

Wi-Fi discovery is asynchronous. Result indexes are zero-based, matching the existing network-management API.

```lua
wifi.scanStart(false)           -- optional argument includes hidden networks

function update()
    if wifi.scanStatus() == "complete" then
        for i = 0, wifi.scanCount() - 1 do
            local network = wifi.scanGet(i)
            sys.serialPrint(network.ssid .. " " .. network.rssi .. " dBm " .. network.bssid)
        end
    end
end
```

Each Wi-Fi result contains `ssid`, `bssid`, `rssi`, `channel`, and numeric `encryption` fields.

### ESP-NOW

ESP-NOW is initialized at boot. Add a peer before sending; MAC addresses use `AA:BB:CC:DD:EE:FF` format. `receive()` returns the latest received `{mac, data}` packet, or `nil`.

```lua
espnow.addPeer("AA:BB:CC:DD:EE:FF")
espnow.send("AA:BB:CC:DD:EE:FF", "hello")

local packet = espnow.receive()
if packet then
    sys.serialPrint(packet.mac .. ": " .. packet.data)
end
```

### Http/Json

`http.fetchStart(url [, timeout_ms])` starts a request in the background, so the app can keep drawing while the network request runs. Only one request may be active; retrieve its result before starting another.

```lua
local started, err = http.fetchStart(
    "https://api.open-meteo.com/v1/forecast?latitude=52.52&longitude=13.41&current=temperature_2m")
if not started then
    sys.serialPrint(err)
end

function update()
    if http.fetchStatus() == "complete" then
        local response, fetch_err = http.fetchResult()
        if not response then
            sys.serialPrint(fetch_err)
        elseif response.ok then
            local data, json_err = http.jsonParse(response)
            if data then
                gfx.clearScreen()
                gfx.drawText(tostring(data.current.temperature_2m), 10, 30)
            else
                sys.serialPrint(json_err)
            end
        else
            sys.serialPrint(response.error)
        end
    end
end
```

`http.fetchStatus()` returns `"idle"`, `"running"`, or `"complete"`. `http.fetchResult()` returns the response table once complete, then returns the service to `"idle"`; before completion it returns `nil, error`. The response has `status_code`, `ok`, `body`, and `error` fields. `http.jsonParse(value)` accepts either a JSON string or this response table and returns `lua_table, error`.

Closing the app discards an unread response. An in-progress request may finish in the background using its timeout; a new request cannot start until it finishes.

> **Deprecated:** `http.fetch(url [, timeout_ms])` remains available for compatibility, but blocks the app loop until the request finishes. Prefer `http.fetchStart`, `http.fetchStatus`, and `http.fetchResult`.

### BLE scanning

BLE scanning is also asynchronous and uses the framework's bundled ESP32 BLE library. The optional duration is in seconds and active scanning is enabled by default.

```lua
ble.scanStart(5, true)

function update()
    if ble.scanStatus() == "complete" then
        for i = 0, ble.scanCount() - 1 do
            local device = ble.scanGet(i)
            sys.serialPrint(device.address .. " " .. device.rssi .. " dBm " .. device.name)
            for _, uuid in ipairs(device.service_uuids) do
                sys.serialPrint("service " .. uuid)
            end
        end
    end
end
```

BLE results contain `address`, `address_type`, `rssi`, `name`, `service_uuids`, `service_data_uuids`, `service_data`, `manufacturer_data`, and `payload`. `appearance` and `tx_power` are present when advertised. Binary values are Lua arrays of byte integers from 0 to 255.

Use the deep advertisement parser to inspect every complete AD structure, including unknown types:

```lua
local fields = ble.parseAdvert(device.payload)
for _, field in ipairs(fields) do
    sys.serialPrint("AD type=" .. field.type .. " length=" .. field.length)
    if field.name then sys.serialPrint(field.name) end
    if field.uuid then sys.serialPrint(field.uuid) end
end
```

Parser fields always include `type`, `length`, and raw `data`. Known structures may additionally include `name`, `uuid`, `flags`, `tx_power`, or `company_id`. The parser never connects to a device or performs GATT discovery.

### IR

Uses [Arduino IRremote](https://github.com/Arduino-IRremote/Arduino-IRremote) library

`ir.sendProtocol` returns `true` if the signal was sent and `false` if the protocol isn't supported. Protocol names are case-insensitive and ignore separators, and both IRremote names (what `ir.receiveGetProtocol()` returns) and Flipper `.ir` names work (e.g. `NEC`, `NECext`, `Samsung32`, `SIRC`, `SIRC15`, `SIRC20`, `RC5X`). `ir.sendRaw` takes the carrier frequency in kHz (38) or Hz (38000).

```lua
-- Sending 
ir.sendProtocol("NEC", address, command)   -- works for NEC/NECext/Onkyo/Apple, Denon/Sharp,
                                           -- Panasonic/Kaseikyo, JVC, LG, RC5, RC6, Samsung,
                                           -- Sony, Marantz, BoseWave, Lego, FAST, Whynter, MagiQuest

ir.sendRaw({2762, 793, 534, ...}, 38)      -- raw timing array (µs), carrier frequency in kHz

-- Receiving
if ir.receiveAvbl() then
    local protocol = ir.receiveGetProtocol()
    local address  = ir.receiveGetAddress()
    local command  = ir.receiveGetCmd()
    ir.receiveResume()  -- must call this after reading a result to listen for the next signal
end
```

### NFC (CC1101 + NFC cap)

Needs the CC1101 + NFC cap (the firmware detects it at boot, a cap icon shows in the status bar). Uses M5Stack's M5Unit-NFC library. Only NFC-A cards are scanned for now (MIFARE, NTAG, most access cards).

```lua
nfc.available()                -- true if the CC1101 + NFC cap was found at boot
local card, err = nfc.scan()   -- one polling round, call it from update()
nfc.stop()                     -- RF field off (also done automatically when the app closes)
```

`nfc.scan([timeout_ms])` waits up to `timeout_ms` (default 60, 10..1000) for a card, **blocking that long when none is present**, so keep it short. The first call also starts the NFC chip and turns the RF field on (about 100-300 ms once).

It returns a table when a card is present, `nil` when there is none, and `nil, message` if NFC is unavailable or failed to start:

```lua
card = {
    tech = "A",               -- NFC technology
    type = "NTAG 215",        -- card type
    uid = "04:A2:B3:C4",
    uid_len = 4,              -- 4, 7 or 10
    atqa = 68, sak = 0,       -- raw ISO 14443-3 answers
    user_size = 504,          -- bytes of user memory (0 if unknown)
    total_size = 540,
    iso14443_4 = false,
    identified = true,        -- false: the type is only a guess from the SAK byte
    readable = true,          -- nfc.read / nfc.write work for this card
    needs_key = false,        -- MIFARE Classic: every sector needs a key
    unit = 4,                 -- bytes per block: 16 (MIFARE Classic) or 4 (NTAG/Ultralight page)
    blocks = 135,             -- number of blocks/pages
    first_user = 4,           -- first user block/page
    last_user = 129,          -- last user block/page
}
```

#### Reading and writing blocks

After `nfc.scan()` found a card (keep it on the reader), you can read and write single blocks. MIFARE Classic has 16-byte blocks and needs a key per sector, NTAG/Ultralight have 4-byte pages. Other card types (DESFire, ...) are identified but have `readable = false`. Data is a binary Lua string.

```lua
local data, err = nfc.read(block [, access])         -- string of card.unit bytes | nil, error
local ok,   err = nfc.write(block, data [, access])  -- true | nil, error
```

`access` is an optional table: `{ key = "FFFFFFFFFFFF", keyType = "A", force = false }`. `key` (12 hex digits, default `FFFFFFFFFFFF`) and `keyType` (`"A"` or `"B"`) are for MIFARE Classic. Every read or write is one call, so an app can loop over blocks in `update()` and draw a progress bar. If a sector's key is wrong the error mentions "authentication" and further blocks of that sector fail immediately.

Writes are guarded: block 0, MIFARE Classic sector trailers and NTAG config/lock pages are refused (error mentions "protected" or "outside the user area"), and the data is read back and verified. `force = true` lifts both checks and **can permanently lock or brick a card**; nothing in the example apps uses it.

A dump is just a loop that collects the blocks; save it with `storage.writeBytes` (see Storage). The `nfc_dump` and `nfc_write` example apps in this folder do that, with a block range, progress bar, one card per ENTER press and a key prompt.

A card that stays on the cap keeps being reported on every call (identified once, then only its UID is re-checked), and `nfc.scan()` returns `nil` once it is taken away. Compare `card.uid` between calls to notice a change.

See the `nfc_scan` example app in this folder.

### RF RSSI scanner (CC1101 cap)

The receive-only `rf` API sweeps the CC1101 silicon windows: 300-348, 387-464, and 779-928 MHz. The Cap CC1101's nominal RF matching/antenna bands are 315, 433, and 868/915 MHz; it selects the matching RF switch path while sweeping. Antenna response can be reduced away from those nominal bands. It samples RSSI only: it does not decode protocols or transmit.

```lua
rf.available()                            -- true if the CC1101 cap was detected at boot
rf.start("315" [, step_hz [, dwell_ms [, start_hz [, end_hz]]]])
                                            -- true | nil, error; defaults: 200000 Hz, 8 ms, full band
local sample, err = rf.poll()             -- sample table | nil while waiting | nil, error
rf.stop()                                 -- stop receive and leave the radio in standby
```

Fixed-frequency pulse receive is also available for raw edge timing:

```lua
rf.startPulse("433", 433920000 [, bandwidth_hz])
                                            -- true | nil, error; default bandwidth: 812000 Hz
local pulse, err = rf.pollPulse()           -- pulse table | nil while waiting | nil, error
rf.stop()                                   -- stop pulse receive and leave the radio in standby
```

`pulse.duration_us` is the measured time of the previous GDO0 level in microseconds. `pulse.level` is `true` for high and `false` for low. Pulse receive is edge timing only: it does not decode OOK/FSK packets or protocols. It keeps a bounded ring of recent edges and reports one at a time from `rf.pollPulse()`. The frequency and bandwidth must fit the selected band and supported 58-812 kHz receiver bandwidth range.

`step_hz` must be 400..1000000 and `dwell_ms` 3..1000. Optional `start_hz` and `end_hz` narrow the scan, and must both fit inside the selected band. The band argument is `"315"`, `"433"`, or `"868/915"`. The frequency synthesizer advances in roughly 397 Hz increments, so 400 Hz is the smallest non-repeating step; the receiver filter bottoms out at 58 kHz, so finer steps oversample rather than provide equivalent signal separation. The receiver bandwidth is automatically narrowed as the step size decreases. `rf.poll()` returns one sample when its dwell has elapsed:

```lua
sample = {
    frequency_hz = 315000000,
    rssi_dbm = -92.0,
    index = 1,     -- position in this sweep
    count = 241,   -- samples in this sweep for the requested step
}
```

Call `rf.poll()` from `update()` to keep the app responsive. The first `rf.start()` initializes the radio and can take about 150 ms; sampling is nonblocking after that. Starting a new sweep replaces the current one. The firmware stops RF reception automatically when the app closes. RSSI is an uncalibrated channel-power indication, not a spectrum-analyzer measurement; actual antenna response depends on the selected cap RF path.

The `RFScan` example app keeps a separate trace for each band while it remains open. Switching bands restores that band's last trace; each new sweep replaces points only as they are sampled. It targets at most two samples per graph column, avoiding long sweeps with samples the display cannot show distinctly. Use W/S to zoom in/out and A/D to pan; changing the frequency window clears only that band's trace because its frequency axis changed.

Press C in `RFScan` to enter fixed-frequency pulse capture at the selected band's center frequency. A/D shifts the capture frequency by 100 kHz, while W/S shifts it by 500 kHz. Press C again to return to RSSI scanning. B switches bands in either mode.

### GPIO

```lua
gpio.write(pin, value)
gpio.read(pin)
```
Reserved pins (SD card, IR LED/receiver, display, USB, audio, keyboard interrupt, flash and the EXT header) and pins that don't exist on the ESP32-S3 will raise a Lua error if accessed — see `src/core/pins.h` for the full list.

### Sound

Tones only for now (the speaker is small, so beeps and short jingles are what it does best).

```lua
snd.tone(880, 150)          -- frequency in Hz (20..10000), duration in ms (1..60000)
snd.tone(440, 300, 0.5)     -- optional app volume 0.0..1.0 (default 1.0)
snd.stop()                  -- cut the current tone
snd.isPlaying()             -- true while a tone is playing
snd.volume()                -- the user's global volume: 0 (muted) .. 10. Read-only
```

- **Two volumes.** The user controls the *global* volume with **Fn + -** / **Fn + =** (a volume bar appears in the status bar for about a second; the setting is saved). The app volume you pass to `snd.tone` scales *within* that, so an app can be quieter than the user's setting but never louder. Apps can't change the global volume.
- Both volumes use a perceptual (roughly logarithmic) curve, so `0.5` sounds about half as loud and each volume step feels similar. Don't compensate for it yourself.
- When the user has muted the device, `snd.tone` plays nothing and returns `false`. Check `snd.volume() == 0` if your app wants to skip sound effects entirely.
- A new tone replaces the one that is still playing (like Arduino's `tone()`). For a melody, start the next note from `update()` once `snd.isPlaying()` is false.
- Sound stops by itself when the app closes.

### I2C

Crude I2C master on the Grove port: **SDA = GPIO 2, SCL = GPIO 1**. You send raw bytes and read raw bytes back; the app has to know what a given module expects. The internal bus (keyboard, IMU) is separate and not reachable from here.

```lua
if not i2c.begin(100000) then       -- optional clock in Hz, default 100000 (clamped 10 kHz..1 MHz)
    sys.serialPrint("i2c failed")
end

local found = i2c.scan()            -- array of addresses that answered, e.g. {0x44}

i2c.write(0x44, {0x24, 0x00})       -- true if the module ACKed. Takes a table of bytes or a string
local data = i2c.read(0x44, 6)      -- table of 6 bytes, or nil if the module didn't answer

-- most sensors want "write a register number, then read" with a repeated start in between:
local reg = i2c.writeRead(0x68, {0x75}, 1)

i2c.close()                         -- optional, it also happens automatically when the app closes
```

- Addresses are 7-bit and must be `0x08`–`0x77`. Up to 255 bytes per call.
- I2C modules never push data on their own, so "listening" means polling: call `i2c.read` from `update()`.
- GPIO 1 is also the **IR receiver pin**. While I2C is open, `ir.receive*` doesn't work; `i2c.close()` (or closing the app) turns it back on.
- While I2C is open, `gpio.read/write` on pins 1 and 2 raise an error.
- Calling `i2c.write/read/writeRead/scan` before `i2c.begin()` raises an error.

### USB (HID keyboard / mouse / media keys)

The Cardputer can act as a USB keyboard, mouse and media-key device for a PC, phone or tablet. Nothing USB-related runs until an app calls `usb.begin()`.

**`usb.begin()` re-enumerates the device and the USB serial console goes away until the next reboot** (the same way leaving USB storage mode does). `sys.serialPrint` output is dropped after that. Flash with the G0 button held if auto-reset into the bootloader stops working.

Nothing blocks: every call queues HID reports and returns, and the firmware sends them in the background as the host polls. When the app closes, unsent reports are dropped and every key/button is released.

```lua
usb.begin()                     -- start HID (true on success, safe to call again)
usb.started()                   -- begin() was called since boot
usb.connected()                 -- a host has enumerated us and is awake: wait for this before typing

-- Keyboard. `key` is the integer from on_key(), or a name string.
usb.kbdWrite("Hello\n")         -- type UTF-8 text (\n = Enter, \t = Tab); true if all of it was queued
usb.kbdTap("enter")             -- press + release
usb.kbdPress("ctrl")            -- hold (up to 6 keys + modifiers)
usb.kbdTap('c')
usb.kbdRelease("ctrl")
usb.kbdReleaseAll()
usb.kbdPending()                -- reports still waiting to be sent (0 = idle)
usb.kbdLeds()                   -- host LED state: { num = bool, caps = bool, scroll = bool }

usb.setLayout("pl")             -- layout the HOST uses for kbdWrite: "us" (default) or "pl"
usb.getLayout()

-- Media / system keys
usb.consumer("volup")           -- volup voldown mute playpause next prev stop eject brightup
                                -- brightdown home back search calculator mail browser, or a raw usage number

-- Mouse
usb.mouseMove(dx, dy, wheel)    -- relative, each clamped to -127..127 per call (wheel optional)
usb.mouseClick("left")          -- left right middle back forward
usb.mousePress("left")
usb.mouseRelease("left")
```

Key names: `enter esc tab backspace delete space up down left right home end pageup pagedown insert capslock printscreen pause menu f1`..`f24`, and the modifiers `ctrl shift alt altgr gui` (plus `l`/`r` prefixed variants such as `rctrl`).

All the calls that send something return `false` (and queue nothing) when no host is connected or the queue is full (about 250 typed characters at once). Check `usb.connected()` first and `usb.kbdPending()` before queueing a long text.

The keyboard sends key *positions*, so the host's layout decides what appears. `usb.kbdWrite` assumes a US layout, or Polish (Programmer's) after `usb.setLayout("pl")`, which adds `ą ć ę ł ń ó ś ź ż` as AltGr combos. Characters the layout can't type are skipped. If the host has Caps Lock on, letters come out inverted.

### UI widgets

**Scrolling list:**
```lua
gfx.listClr()
gfx.listAddItem("Option 1")
gfx.listAddItem("Option 2")
gfx.listDraw()

function on_key(key)
    local selected = gfx.listHandleKey(key)  -- returns the selected index on Enter, -1 otherwise
    gfx.listDraw()
    if selected == 0 then
        -- "Option 1" was chosen
    end
end
```

**Text input:**
```lua
gfx.textInputStart("Enter SSID:", false)  -- prompt, mask (true for passwords)
gfx.textInputDraw()

function on_key(key)
    local result = gfx.textInputHandleKey(key)
    gfx.textInputDraw()
    if result == 1 then
        local value = gfx.textInputGetVal()
    elseif result == 2 then
        -- backspace pressed on an empty field — treat as "cancelled"
    end
end
```

**File browser:**
```lua
gfx.fileBrowserStart("/singularity/system/ir_db", false)  -- root path, folder-select-only mode; optional 3rd argument: file extension to list (default ".ir", "" = all)
gfx.fileBrowserDraw()

function on_key(key)
    local result = gfx.fileBrowserHandleKey(key)
    gfx.fileBrowserDraw()
    if result == 1 then
        local path = gfx.fileBrowserGetSelectedPath()
    end
end
```
Navigation is constrained to the given root path — `..` appears when inside a subfolder, and you can never browse above the root.

### Config

```lua
cnfig.setThemeColor(0x07E0)   -- applies immediately and persists to config.lua
cnfig.setBootDelay(3000)      -- clamped to 1000–10000ms internally
cnfig.setTimezone("CET-1CEST,M3.5.0,M10.5.0/3")   -- POSIX TZ string for the status bar clock and sys.time(), persists
cnfig.setSleepTimeout(5)      -- auto-sleep after this many idle minutes (no key press) while in the menu, 0 = never sleep; default 5, max 1440, persists
local minutes = cnfig.getSleepTimeout()
cnfig.setAppSleepTimeout(30)  -- same, but while an app is open; default 30, 0 = never sleep while an app is open, persists
local app_minutes = cnfig.getAppSleepTimeout()
```

Auto-sleep wakes on any key. Both timeouts are editable in the built-in Config app ("Set Auto Sleep" / "Set App Sleep") and stored as `sleep_minutes` / `app_sleep_minutes` in `config.lua`. It is skipped while an app is emulating an NFC tag. Apps that only wait for outside events (IR, ESP-NOW, BLE...) with no key presses stop receiving while the device sleeps, so they should call `sys.setSleepTimeout(0)`.

### Misc

```lua
millis()                        -- returns ms since boot delay example : if millis() - last_trigger(registered with millis) < interval then
serial_print("debug message")   -- prints to the USB serial console
```

### Extra info that doesnt fit any category

- DO NOT USE while True do it will break the firmware and require a restart
- After a app closes the whole state gets wiped therefore to carry any information between app lanuches you need to store them in a file
- The top status bar reserves 20px at the top of the screen
- If something is missing check lua_bindings.cpp (some bindings are redundant)
- Max script file size is 32KB while 160KB is mostly free for modules/values
- minimize redrawing the elements, only draw the delta between frames if possible
- **Resource limits:** each app may use about 96KB of Lua memory. Exceeding it (or dropping the device's free heap below ~16KB) kills the app with an "Out of memory" screen and frees everything
- **Watchdog:** a single call (app start, `update()`, `on_key()`) that runs longer than 3 seconds is killed, so `while true do` no longer hangs the device. Time spent inside `http.fetch` / `wifi.connect` does not count. Press ESC after a kill to return to the menu
- An uncaught error in the app's top-level code or in `update()` also stops the app and shows the error until you press ESC
---@meta _
-- Singularity Firmware Lua API (editor hints only, do not copy to the SD card)

---@class WifiNetwork
---@field ssid string
---@field bssid string
---@field rssi integer
---@field channel integer
---@field encryption integer

---@class BleDevice
---@field address string
---@field address_type integer
---@field rssi integer
---@field name string
---@field service_uuids string[]
---@field service_data_uuids string[]
---@field service_data table
---@field manufacturer_data integer[]
---@field payload integer[]
---@field appearance? integer
---@field tx_power? integer

---@class AdField
---@field type integer
---@field length integer
---@field data integer[]
---@field name? string
---@field uuid? string
---@field flags? integer
---@field tx_power? integer
---@field company_id? integer

---@class NfcCard
---@field tech string
---@field type string
---@field uid string
---@field uid_len integer
---@field atqa integer
---@field sak integer
---@field user_size integer
---@field total_size integer
---@field iso14443_4 boolean
---@field identified boolean
---@field readable boolean
---@field needs_key boolean
---@field unit integer
---@field blocks integer
---@field first_user integer
---@field last_user integer

---@class NfcAccess
---@field key? string 12 hex digits
---@field keyType? "A"|"B"
---@field force? boolean can permanently brick a card

---@class RfSample
---@field frequency_hz integer
---@field rssi_dbm number
---@field index integer
---@field count integer

---@class RfPulse
---@field duration_us integer
---@field level boolean

---@class HttpResponse
---@field status_code integer
---@field ok boolean
---@field body string
---@field error string

---@class TimeTable
---@field year integer
---@field month integer
---@field day integer
---@field hour integer
---@field min integer
---@field sec integer
---@field wday integer 1 = Sunday
---@field yday integer

---@class gfxlib
gfx = {}
---Default size 2, white
---@param text string
---@param x integer
---@param y integer
---@param size? integer
---@param color? integer
function gfx.drawText(text, x, y, size, color) end
---Keeps the status bar
function gfx.clearScreen() end
---RGB565
---@param color integer
function gfx.setColor(color) end
---@param x integer
---@param y integer
---@param w integer
---@param h integer
function gfx.drawRect(x, y, w, h) end
---@param x integer
---@param y integer
---@param w integer
---@param h integer
function gfx.drawRectF(x, y, w, h) end
---@param x0 integer
---@param y0 integer
---@param x1 integer
---@param y1 integer
function gfx.drawLine(x0, y0, x1, y1) end
---@param x0 integer
---@param y0 integer
---@param x1 integer
---@param y1 integer
---@param x2 integer
---@param y2 integer
function gfx.drawTri(x0, y0, x1, y1, x2, y2) end
---@param x0 integer
---@param y0 integer
---@param x1 integer
---@param y1 integer
---@param x2 integer
---@param y2 integer
function gfx.drawTriF(x0, y0, x1, y1, x2, y2) end
---@param x integer
---@param y integer
---@param radius integer
function gfx.drawCircle(x, y, radius) end
---@param x integer
---@param y integer
---@param radius integer
function gfx.drawCircleF(x, y, radius) end
function gfx.drawStatusBar() end
function gfx.listClr() end
---@param text string
function gfx.listAddItem(text) end
function gfx.listDraw() end
---Selected index on Enter, else -1
---@param key integer
---@return integer
function gfx.listHandleKey(key) end
---@param prompt string
---@param mask boolean
function gfx.textInputStart(prompt, mask) end
function gfx.textInputDraw() end
---1 submitted, 2 cancelled
---@param key integer
---@return integer
function gfx.textInputHandleKey(key) end
---@return string
function gfx.textInputGetVal() end
---@param root string
---@param folderOnly boolean
---@param extension? string
function gfx.fileBrowserStart(root, folderOnly, extension) end
function gfx.fileBrowserDraw() end
---@param key integer
---@return integer
function gfx.fileBrowserHandleKey(key) end
---@return string
function gfx.fileBrowserGetSelectedPath() end

---@class syslib
sys = {}
---@param key integer
---@return boolean
function sys.keyPressed(key) end
---@return integer
function sys.millis() end
---@param text string
function sys.serialPrint(text) end
---@return table
function sys.getImu() end
---@return string?
function sys.appDir() end
---"esc")
---@param wake? "any
---@return "`"
function sys.sleep(wake) end
---0 = never, nil = configured
---@param minutes? integer
function sys.setSleepTimeout(minutes) end
---@return integer
function sys.getSleepTimeout() end
---@return boolean
function sys.ntpSynced() end
---@return TimeTable?
function sys.time() end
---@return integer?
function sys.epoch() end

---@class storagelib
storage = {}
---@param path string
---@return string?
function storage.read(path) end
---@param path string
---@param content string
function storage.write(path, content) end
---@param path string
---@return boolean
function storage.exists(path) end
---@param path string
---@param data string
---@param append? boolean
function storage.writeBytes(path, data, append) end
---@param path string
---@param offset integer
---@param length integer
---@return string?
function storage.readBytes(path, offset, length) end
---@param path string
---@return integer?
function storage.size(path) end
---@param path string
---@param text string
function storage.append(path, text) end
---Folders are deleted recursively
---@param path string
function storage.delete(path) end
---@param path string
---@return string[]
function storage.list(path) end
---@param path string
---@return boolean
function storage.isDir(path) end
---@param path string
function storage.mkdir(path) end
---@param from string
---@param to string
function storage.copy(from, to) end
---@param from string
---@param to string
function storage.move(from, to) end

---@class wifilib
wifi = {}
---Blocking
---@param ssid string
---@param password string
---@return boolean
function wifi.connect(ssid, password) end
---@return boolean
function wifi.connected() end
---@return string
function wifi.getIP() end
---@return string
function wifi.getSSID() end
---@return integer
function wifi.getRssi() end
function wifi.disconnect() end
---@param ssid string
---@param password string
function wifi.addNetwork(ssid, password) end
---@param index integer
function wifi.remNetwork(index) end
---@return integer
function wifi.getNetworkCount() end
---@param index integer
---@return string
function wifi.getNetworkSSID(index) end
---@param enabled boolean
function wifi.setAutoconnect(enabled) end
---@return boolean
function wifi.getAutoconnect() end
---@param hidden? boolean
---@return boolean
function wifi.scanStart(hidden) end
---@return string
function wifi.scanStatus() end
---@return integer
function wifi.scanCount() end
---Zero-based
---@param index integer
---@return WifiNetwork
function wifi.scanGet(index) end

---@class espnowlib
espnow = {}
---@param mac string
---@return boolean
function espnow.addPeer(mac) end
---@param mac string
---@param data string
---@return boolean
function espnow.send(mac, data) end
---@return {mac:string, data:string}?
function espnow.receive() end

---@class httplib
http = {}
---@param url string
---@param timeout_ms? integer
---@return boolean
---@return string?
function http.fetchStart(url, timeout_ms) end
---@return string
function http.fetchStatus() end
---@return HttpResponse?
---@return string?
function http.fetchResult() end
---Deprecated, blocking
---@param url string
---@param timeout_ms? integer
---@return HttpResponse
function http.fetch(url, timeout_ms) end
---@param value string|HttpResponse
---@return table?
---@return string?
function http.jsonParse(value) end

---@class blelib
ble = {}
---@param seconds? integer
---@param active? boolean
---@return boolean
function ble.scanStart(seconds, active) end
---@return string
function ble.scanStatus() end
---@return integer
function ble.scanCount() end
---Zero-based
---@param index integer
---@return BleDevice
function ble.scanGet(index) end
---@param payload integer[]
---@return AdField[]
function ble.parseAdvert(payload) end

---@class irlib
ir = {}
---@param protocol string
---@param address integer
---@param command integer
---@return boolean
function ir.sendProtocol(protocol, address, command) end
---@param timings integer[]
---@param frequency integer
function ir.sendRaw(timings, frequency) end
---@return boolean
function ir.receiveAvbl() end
function ir.receiveResume() end
---@return string
function ir.receiveGetRes() end
---@return string
function ir.receiveGetProtocol() end
---@return integer
function ir.receiveGetAddress() end
---@return integer
function ir.receiveGetCmd() end

---@class nfclib
nfc = {}
---@return boolean
function nfc.available() end
---@param timeout_ms? integer
---@return NfcCard?
---@return string?
function nfc.scan(timeout_ms) end
function nfc.stop() end
---@param block integer
---@param access? NfcAccess
---@return string?
---@return string?
function nfc.read(block, access) end
---@param block integer
---@param data string
---@param access? NfcAccess
---@return boolean?
---@return string?
function nfc.write(block, data, access) end

---@class rflib
rf = {}
---@return boolean
function rf.available() end
---@param band "315"|"433"|"868/915"
---@param step_hz? integer
---@param dwell_ms? integer
---@param start_hz? integer
---@param end_hz? integer
---@return boolean?
---@return string?
function rf.start(band, step_hz, dwell_ms, start_hz, end_hz) end
---@return RfSample?
---@return string?
function rf.poll() end
---@param band "315"|"433"|"868/915"
---@param frequency_hz integer
---@param bandwidth_hz? integer
---@return boolean?
---@return string?
function rf.startPulse(band, frequency_hz, bandwidth_hz) end
---@return RfPulse?
---@return string?
function rf.pollPulse() end
function rf.stop() end

---@class gpiolib
gpio = {}
---@param pin integer
---@param value integer
function gpio.write(pin, value) end
---@param pin integer
---@return integer
function gpio.read(pin) end

---@class sndlib
snd = {}
---@param frequency integer
---@param ms integer
---@param volume? number
---@return boolean
function snd.tone(frequency, ms, volume) end
function snd.stop() end
---@return boolean
function snd.isPlaying() end
---0..10
---@return integer
function snd.volume() end

---@class i2clib
i2c = {}
---@param hz? integer
---@return boolean
function i2c.begin(hz) end
---@return integer[]
function i2c.scan() end
---@param address integer
---@param data integer[]|string
---@return boolean
function i2c.write(address, data) end
---@param address integer
---@param length integer
---@return integer[]?
function i2c.read(address, length) end
---@param address integer
---@param data integer[]|string
---@param length integer
---@return integer[]?
function i2c.writeRead(address, data, length) end
function i2c.close() end

---@class usblib
usb = {}
---Drops USB serial until reboot
---@return boolean
function usb.begin() end
---@return boolean
function usb.started() end
---@return boolean
function usb.connected() end
---@param text string
---@return boolean
function usb.kbdWrite(text) end
---@param key integer|string
---@return boolean
function usb.kbdTap(key) end
---@param key integer|string
---@return boolean
function usb.kbdPress(key) end
---@param key integer|string
---@return boolean
function usb.kbdRelease(key) end
---@return boolean
function usb.kbdReleaseAll() end
---@return integer
function usb.kbdPending() end
---@return {num:boolean, caps:boolean, scroll:boolean}
function usb.kbdLeds() end
---@param layout "us"|"pl"
function usb.setLayout(layout) end
---@return string
function usb.getLayout() end
---@param usage string|integer
---@return boolean
function usb.consumer(usage) end
---@param dx integer
---@param dy integer
---@param wheel? integer
---@return boolean
function usb.mouseMove(dx, dy, wheel) end
---@param button string
---@return boolean
function usb.mouseClick(button) end
---@param button string
---@return boolean
function usb.mousePress(button) end
---@param button string
---@return boolean
function usb.mouseRelease(button) end

---@class cnfiglib
cnfig = {}
---@param color integer
function cnfig.setThemeColor(color) end
---@param ms integer
function cnfig.setBootDelay(ms) end
---@param tz string
function cnfig.setTimezone(tz) end
---@param minutes integer
function cnfig.setSleepTimeout(minutes) end
---@return integer
function cnfig.getSleepTimeout() end
---@param minutes integer
function cnfig.setAppSleepTimeout(minutes) end
---@return integer
function cnfig.getAppSleepTimeout() end

---@return integer
function millis() end
---@param text string
function serial_print(text) end

---@return integer
function gfx.listGetSelIndex() end
---@return string
function gfx.listGetSelText() end

---@param type string Tag type as returned by nfc.scan()
---@return integer?
function nfc.emulateMemSize(type) end
---Only NTAG 2xx and MIFARE Ultralight
---@param type string
---@param uid string 4 or 7 bytes of hex
---@param data string
---@return boolean?
---@return string?
function nfc.emulateStart(type, uid, data) end
function nfc.emulateUpdate() end
---@return boolean
function nfc.emulateActive() end
---@return "off"|"idle"|"ready"|"active"|"halt"|""
function nfc.emulateState() end
function nfc.emulateStop() end

---TODO: check the generated types
---@param path string
---@return any ...
function storage.remove(path) end

---TODO: check the generated types
---@param g_lua_framebuffer_enabled boolean
---@return any ...
function gfx.setFramebuffer(g_lua_framebuffer_enabled) end

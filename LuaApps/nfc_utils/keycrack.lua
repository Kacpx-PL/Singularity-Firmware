-- Shared MIFARE Classic key-cracking engine, used by Dump, Write and Find Keys.
-- Not a screen (no .open/.update/.on_key): the caller embeds an instance of this inside its own
-- state machine and drives it with :tick() once per frame.
--
-- Keys live in a .bin file now, 12 raw bytes per key, no separators, no comments - so nothing
-- has to be parsed and nothing has to be held in RAM. The old version of this file loaded the
-- whole .keys file, walked it line by line and built an array of every key before it tried one;
-- that array was the RAM problem on a big list. This version keeps a 1 KB window and walks the
-- 12-byte records inside it, refilling when the window runs out, so resident memory is the same
-- for 200 keys and for 200,000.
--
-- Sectors, not blocks: a MIFARE Classic key authenticates a whole sector, so this only tries
-- each key against one block per sector (the sector trailer). It also remembers the last key
-- that worked and tries that one first on the next sector, since most real cards use the same
-- key everywhere - when that's true the whole card resolves in roughly one pass, not
-- (key count) attempts per sector. A seed map (e.g. this session's existing key map for the
-- card) lets already-known sectors be skipped entirely.
--
-- Sources. A source is anything with :next():reset():count():close() and is opened once per
-- crack and reset per sector. Two are provided: open_bin() streams a file, and PRIORITY_KEYS
-- (a five-key list_source) is chained in front of it so a card on the well-known Fudan/NFC
-- Forum default keys is done in under ten attempts without the file being read at all.
--
-- If the storage API names differ on your build, this is the only block to touch:
--   storage.readBytes(path, offset, len) -> string | nil   (a window, not the whole file)
--   storage.size(path)                   -> bytes | nil
local M = {}

local ATTEMPTS_PER_FRAME = 6
local LIVENESS_EVERY = 40 -- re-check the card is still there every this many attempts
local RECORD = 12         -- bytes per key in the .bin file
local CHUNK = 1024        -- window size; deliberately not a multiple of 12, so records straddle
local DEDUPE_RING = 64    -- recently-tried keys remembered, so duplicate records cost nothing
local HEXPAT = "^%x%x%x%x%x%x%x%x%x%x%x%x$"

-- ------------------------------------------------------------------ sources

local function read_at(path, off, len)
    local ok, data = pcall(storage.readBytes, path, off, len)
    if ok and type(data) == "string" then return data end
    return nil
end

-- Size without holding the file: storage.size when it exists, otherwise a chunked count.
local function file_size(path)
    local ok, n = pcall(storage.size, path)
    if ok and type(n) == "number" then return n end
    local total, off = 0, 0
    while true do
        local d = read_at(path, off, CHUNK)
        if not d or #d == 0 then break end
        total = total + #d
        off = off + #d
        if #d < CHUNK then break end
    end
    return total
end

-- open_bin(path) -> source, nil | nil, err
-- Rejects anything that isn't a whole number of 12-byte records up front. A file that is off by
-- even one byte stays readable but every record after the break is shifted, and the only symptom
-- is keys that "should" work silently not working - so it is worth failing loudly here.
function M.open_bin(path)
    if not storage.exists or not storage.exists(path) then return nil, "no such file" end
    local size = file_size(path)
    if not size or size == 0 then return nil, "file is empty or unreadable" end
    local rem = size % RECORD
    if rem ~= 0 then
        return nil, string.format("%d bytes is not a multiple of %d (off by %d)", size, RECORD, rem)
    end

    local self = {
        path = path,
        safe = size - rem,
        total = size // RECORD,
        idx = 0,
        off = 0,
        buf = "",
        pos = 1,
        limit = 0,
        eof = false,
    }

    function self:pull()
        local rem_bytes = (self.pos <= self.limit) and self.buf:sub(self.pos) or ""
        local data = read_at(self.path, self.off, CHUNK)
        if not data or #data == 0 then
            self.eof = true
            self.buf, self.pos, self.limit = "", 1, 0
            return false
        end
        self.off = self.off + #data
        if #data < CHUNK or self.off >= self.safe then self.eof = true end
        self.buf = rem_bytes .. data
        self.pos, self.limit = 1, #self.buf
        return true
    end

    function self:next()
        while (self.limit - self.pos + 1) < RECORD do
            if self.eof then break end
            if not self:pull() then break end
        end
        if (self.limit - self.pos + 1) < RECORD then return nil end
        local rec = self.buf:sub(self.pos, self.pos + RECORD - 1)
        self.pos = self.pos + RECORD
        self.idx = self.idx + 1
        return rec
    end

    function self:reset()
        self.idx, self.off, self.buf, self.pos, self.limit, self.eof = 0, 0, "", 1, 0, false
    end

    function self:count() return self.total end

    function self:close()
        self.buf, self.pos, self.limit = "", 1, 0
    end

    return self
end

-- list_source(keys) -> source over a small fixed array (already in RAM; used for the defaults).
function M.list_source(keys)
    local self = { keys = keys, i = 0 }
    function self:next()
        self.i = self.i + 1
        return self.keys[self.i]
    end
    function self:reset() self.i = 0 end
    function self:count() return #self.keys end
    function self:close() end
    return self
end

-- chain(a, b, ...) -> a single source that runs each part in order and resets all of them.
function M.chain(...)
    local parts = { ... }
    local self = { n = 1, idx = 0 }
    function self:next()
        while self.n <= #parts do
            local k = parts[self.n]:next()
            if k then
                self.idx = self.idx + 1
                return k
            end
            self.n = self.n + 1
        end
        return nil
    end
    function self:reset()
        self.n, self.idx = 1, 0
        for _, p in ipairs(parts) do p:reset() end
    end
    function self:count()
        local total = 0
        for _, p in ipairs(parts) do total = total + (p:count() or 0) end
        return total
    end
    function self:close()
        for _, p in ipairs(parts) do p:close() end
    end
    return self
end

-- The keys nearly every Chinese clone and every factory-issued card is left on. Tried before the
-- file so the common case never touches storage.
M.PRIORITY_KEYS = {
    "FFFFFFFFFFFF", -- factory default, key A and B
    "A0A1A2A3A4A5", -- Fudan FM11RF08S / NFC Forum MAD
    "D3F7D3F7D3F7", -- NFC Forum NDEF default
    "B0B1B2B3B4B5", -- second MAD key
    "000000000000",
}

-- ------------------------------------------------------------------ cracker

-- new(ctx, card, source, seed, max_per_sector) -> cracker
--   ctx            : the app's shared context (used for ctx.sector_layout)
--   card           : the table nfc.scan() returned for the card currently on the reader
--   source         : a key source (see above) - already chained with PRIORITY_KEYS if wanted
--   seed           : optional { [sector_index] = key } of sectors already known - these are skipped
--   max_per_sector : optional cap on attempts per sector, for when walking a huge file against
--                    one stubborn sector is worse than moving on and coming back later
function M.new(ctx, card, source, seed, max_per_sector)
    local self = {
        sectors = ctx.sector_layout(card.blocks),
        src = source,
        max_per_sector = max_per_sector,
        ring = {},
        ring_n = 0,
        seen = {},
        results = {},
        sec_idx = 1,
        phase = "list",
        last_good_key = nil,
        tried = 0,
        attempts_since_check = 0,
        done = false,
        last_found_sector = nil,
    }

    if seed then
        for idx, key in pairs(seed) do self.results[idx] = key end
    end

    local function remember(key)
        self.ring_n = self.ring_n % DEDUPE_RING + 1
        local old = self.ring[self.ring_n]
        if old then self.seen[old] = nil end
        self.ring[self.ring_n] = key
        self.seen[key] = true
    end

    -- Next key worth trying: skips duplicate records and anything that isn't 12 hex digits.
    local function next_key()
        while true do
            local k = self.src:next()
            if not k then return nil end
            k = k:upper()
            if k:match(HEXPAT) and not self.seen[k] then
                remember(k)
                return k
            end
        end
    end

    local function start_sector()
        self.attempts_since_check = 0
        self.tried = 0
        while self.sec_idx <= #self.sectors and self.results[self.sec_idx] do
            self.sec_idx = self.sec_idx + 1
        end
        if self.sec_idx > #self.sectors then
            self.done = true
            return
        end
        self.src:reset()
        if self.last_good_key then
            self.phase = "lastkey"
        else
            self.phase = "list"
        end
    end

    local function attempt()
        self.last_found_sector = nil
        local trailer = self.sectors[self.sec_idx].trailer
        local key
        if self.phase == "lastkey" then
            key = self.last_good_key
        else
            if self.max_per_sector and self.tried >= self.max_per_sector then
                self.results[self.sec_idx] = false
                self.sec_idx = self.sec_idx + 1
                start_sector()
                return
            end
            key = next_key()
            if not key then
                self.results[self.sec_idx] = false
                self.sec_idx = self.sec_idx + 1
                start_sector()
                return
            end
        end

        self.tried = self.tried + 1
        self.attempts_since_check = self.attempts_since_check + 1
        if nfc.read(trailer, { key = key, keyType = "A" }) then
            self.results[self.sec_idx] = key
            self.last_good_key = key
            self.last_found_sector = self.sec_idx
            self.sec_idx = self.sec_idx + 1
            start_sector()
            return
        end

        if self.phase == "lastkey" then self.phase = "list" end
    end

    start_sector() -- skip past any sectors the seed map already covers (may finish immediately)

    -- tick(on_found) runs a small batch of attempts. on_found(sector_index, key) fires once for
    -- each sector newly cracked during this tick, so the caller can play a sound / update a map.
    -- Returns "done" | "removed" | "running".
    function self:tick(on_found)
        if self.done then return "done" end
        for _ = 1, ATTEMPTS_PER_FRAME do
            if self.done then break end
            attempt()
            if self.last_found_sector and on_found then
                on_found(self.last_found_sector, self.results[self.last_found_sector])
            end
            if self.attempts_since_check >= LIVENESS_EVERY then
                self.attempts_since_check = 0
                if not nfc.scan(60) then return "removed" end
            end
        end
        return self.done and "done" or "running"
    end

    -- progress() -> sector index, sector total, key index, key total (for a progress bar)
    function self:progress()
        return self.sec_idx, #self.sectors, self.src.idx or 0, self.src:count() or 0
    end

    -- result_map() -> { [sector_index] = key } for every sector cracked so far (seed included)
    function self:result_map()
        local m = {}
        for i, v in pairs(self.results) do if v then m[i] = v end end
        return m
    end

    function self:sector_count()
        return #self.sectors
    end

    function self:battery_left()
        local left = 0
        for i = self.sec_idx, #self.sectors do
            if not self.results[i] then left = left + 1 end
        end
        return left
    end

    return self
end

return M

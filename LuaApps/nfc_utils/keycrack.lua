-- Shared MIFARE Classic key-cracking engine, used by Dump, Write and Find Keys.
-- Not a screen (no .open/.update/.on_key): the caller embeds an instance of this inside its own
-- state machine and drives it with :tick() once per frame.
--
-- Sectors, not blocks: a MIFARE Classic key authenticates a whole sector, so this only tries
-- each key against one block per sector (the sector trailer). It also remembers the last key
-- that worked and tries that one first on the next sector, since most real cards use the same
-- key everywhere - when that's true the whole card resolves in roughly one pass, not
-- (key count) attempts per sector. A seed map (e.g. this session's existing key map for the
-- card) lets already-known sectors be skipped entirely.
local M = {}

local ATTEMPTS_PER_FRAME = 6
local LIVENESS_EVERY = 40 -- re-check the card is still there every this many attempts

-- parse_keys_file(path) -> keys (array of 12-hex-char strings, de-duplicated, file order),
-- bad_line_count. A line is a key if it's 12 hex digits; blank lines and "#" comments are
-- skipped; anything else counts as a bad line.
function M.parse_keys_file(path)
    local content = storage_read(path)
    if not content then return nil, "could not read that file" end

    local list, seen, bad = {}, {}, 0
    for line in content:gmatch("[^\r\n]+") do
        local trimmed = line:match("^%s*(.-)%s*$")
        if trimmed == "" or trimmed:sub(1, 1) == "#" then
            -- blank or comment line
        elseif trimmed:match("^%x%x%x%x%x%x%x%x%x%x%x%x$") then
            local up = trimmed:upper()
            if not seen[up] then
                seen[up] = true
                list[#list + 1] = up
            end
        else
            bad = bad + 1
        end
    end
    return list, bad
end

-- new(ctx, card, keys, seed) -> cracker
--   ctx  : the app's shared context (used for ctx.sector_layout)
--   card : the table nfc.scan() returned for the card currently on the reader
--   keys : array of 12-hex-char keys to try, in priority order
--   seed : optional { [sector_index] = key } of sectors already known - these are skipped
function M.new(ctx, card, keys, seed)
    local self = {
        sectors = ctx.sector_layout(card.blocks),
        keys = keys,
        results = {},
        sec_idx = 1,
        phase = "list",
        key_idx = 1,
        last_good_key = nil,
        attempts_since_check = 0,
        done = false,
        last_found_sector = nil,
    }

    if seed then
        for idx, key in pairs(seed) do self.results[idx] = key end
    end

    local function start_sector()
        self.attempts_since_check = 0
        while self.sec_idx <= #self.sectors and self.results[self.sec_idx] do
            self.sec_idx = self.sec_idx + 1
        end
        if self.sec_idx > #self.sectors then
            self.done = true
            return
        end
        if self.last_good_key then
            self.phase = "lastkey"
        else
            self.phase, self.key_idx = "list", 1
        end
    end

    local function attempt()
        self.last_found_sector = nil
        local trailer = self.sectors[self.sec_idx].trailer
        local key
        if self.phase == "lastkey" then
            key = self.last_good_key
        else
            if self.key_idx > #self.keys then
                self.results[self.sec_idx] = false
                self.sec_idx = self.sec_idx + 1
                start_sector()
                return
            end
            key = self.keys[self.key_idx]
        end

        self.attempts_since_check = self.attempts_since_check + 1
        if nfc.read(trailer, { key = key, keyType = "A" }) then
            self.results[self.sec_idx] = key
            self.last_good_key = key
            self.last_found_sector = self.sec_idx
            self.sec_idx = self.sec_idx + 1
            start_sector()
            return
        end

        if self.phase == "lastkey" then
            self.phase, self.key_idx = "list", 1
        else
            self.key_idx = self.key_idx + 1
        end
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
        return self.sec_idx, #self.sectors, self.key_idx, #self.keys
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

    return self
end

return M

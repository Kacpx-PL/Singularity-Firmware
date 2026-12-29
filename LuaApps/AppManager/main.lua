local ROOT = "/singularity/apps"
local ownDir = sys.appDir()
local currentDir = ROOT
local entries = {}
local entryTypes = {}
local browseSelected = 0
local mode = "browse"
local selectedPath = nil
local textAction = nil
local confirmAction = nil
local destinationAction = nil
local status = ""

local icons = {
    "icon_cog", "icon_globe", "icon_msdicon", "icon_iricon",
    "icon_command", "icon_code", "icon_file", "icon_bluetooth",
    "icon_tool", "icon_wifi", "icon_calc", "icon_game",
    "icon_module", "icon_bin", "icon_nfc", "icon_usb",
    "icon_rf", "icon_folder"
}

local function basename(path)
    return path:match("([^/]+)$") or path
end

local function trimSlashes(path)
    return (path:gsub("/+$", ""):gsub("^$", "/"))
end

local function isWithin(path, dir)
    if not path or not dir then return false end
    return path == dir or path:sub(1, #dir + 1) == dir .. "/"
end

local function protectsOwn(path)
    return ownDir and isWithin(ownDir, path)
end

local function escapeLuaString(value)
    value = value:gsub("\\", "\\\\")
    value = value:gsub('"', '\\"')
    value = value:gsub("\r", "\\r")
    value = value:gsub("\n", "\\n")
    return value
end

local function readManifest(path)
    local content = storage.read(path .. "/manifest.lua")
    if not content then return nil end

    local chunk, err = load(content, "@manifest.lua")
    if not chunk then
        sys.serialPrint("Manifest load failed: " .. tostring(err))
        return nil
    end

    local ok, manifest = pcall(chunk)
    if not ok or type(manifest) ~= "table" then
        sys.serialPrint("Manifest parse failed")
        return nil
    end
    return manifest
end

local function updateManifest(path, field, value)
    local manifestPath = path .. "/manifest.lua"
    local content = storage.read(manifestPath)
    local line
    if field == "name" then
        line = '    name = "' .. escapeLuaString(value) .. '",'
    else
        line = '    icon = "' .. value .. '",'
    end

    if content then
        local pattern
        if field == "name" then
            pattern = "name%s*=.-,"
        else
            pattern = "icon%s*=.-,"
        end
        local replaced
        content, replaced = content:gsub(pattern, line)
        if replaced == 0 then
            content = content:gsub("(%s*})(%s*)$", "," .. line .. "\n}")
        end
    else
        content = 'return {\n'
        content = content .. '    type = "folder",\n'
        if field == "name" then
            content = content .. '    name = "' .. escapeLuaString(value) .. '",\n'
            content = content .. '    icon = "icon_folder"\n'
        else
            content = content .. '    name = "' .. escapeLuaString(basename(path)) .. '",\n'
            content = content .. '    icon = "' .. value .. '"\n'
        end
        content = content .. '}\n'
    end
    return storage.write(manifestPath, content)
end

local function refreshBrowse()
    entries = {}
    entryTypes = {}
    browseSelected = 0
    gfx.listClr()

    if currentDir ~= ROOT then
        table.insert(entries, "..")
        gfx.listAddItem("..")
    end

    local names = storage.list(currentDir) or {}
    table.sort(names)
    for _, name in ipairs(names) do
        local base = basename(name)
        local path = currentDir .. "/" .. base
        if storage.isDir(path) then
            table.insert(entries, base)
            local manifest = readManifest(path)
            local entryType = manifest and manifest.type or "folder"
            entryTypes[base] = entryType
            if path == ownDir then
                gfx.listAddItem(base .. "/ [this app]")
            elseif entryType == "app" then
                gfx.listAddItem(base .. "/ [app]")
            else
                gfx.listAddItem(base .. "/ [folder]")
            end
        end
    end

    gfx.clearScreen()
    gfx.drawText("App Manager: " .. currentDir, 4, 24, 1)
    if status ~= "" then gfx.drawText(status, 4, 38, 1) end
    gfx.listDraw()
end

local function openActions()
    gfx.listClr()
    gfx.listAddItem("Copy")
    gfx.listAddItem("Move / Rename")
    local selectedType = entryTypes[basename(selectedPath)] or "folder"
    gfx.listAddItem(selectedType == "app" and "Rename app" or "Rename folder")
    gfx.listAddItem("Change name")
    gfx.listAddItem("Change icon")
    gfx.listAddItem("Delete")
    gfx.clearScreen()
    gfx.drawText("Actions: " .. basename(selectedPath), 4, 24, 1)
    gfx.listDraw()
    mode = "actions"
end

local function startText(action, prompt)
    textAction = action
    gfx.textInputStart(prompt, false)
    gfx.clearScreen()
    gfx.drawText("App Manager", 4, 24, 1)
    gfx.textInputDraw()
    mode = "text"
end

local function confirm(action)
    confirmAction = action
    gfx.clearScreen()
    gfx.drawText(action, 4, 24, 1)
    gfx.drawText(basename(selectedPath), 4, 40, 1)
    gfx.drawText("Enter=yes  Backspace=no", 4, 56, 1)
    mode = "confirm"
end

local function getSelectedBrowsePath(index)
    index = index or browseSelected
    local name = entries[index + 1]
    if not name then return nil end
    if name == ".." then return ".." end
    return currentDir .. "/" .. name
end

local function startDestination(action)
    destinationAction = action
    mode = "destination"
    gfx.fileBrowserStart(ROOT, true)
    gfx.clearScreen()
    gfx.fileBrowserDraw()
end

refreshBrowse()

function on_key(key)
    if mode == "browse" then
        if key == 8 then
            if currentDir ~= ROOT then
                currentDir = currentDir:match("^(.*)/[^/]+$") or ROOT
                refreshBrowse()
            end
            return
        end

        local result = gfx.listHandleKey(key)
        if key == 59 then
            browseSelected = math.max(0, browseSelected - 1)
        elseif key == 46 then
            browseSelected = math.min(#entries - 1, browseSelected + 1)
        end
        gfx.clearScreen()
        gfx.drawText("App Manager: " .. currentDir, 4, 24, 1)
        if status ~= "" then gfx.drawText(status, 4, 38, 1) end
        gfx.listDraw()

        if result >= 0 then
            local path = getSelectedBrowsePath(result)
            if path == ".." then
                currentDir = currentDir:match("^(.*)/[^/]+$") or ROOT
                status = ""
                refreshBrowse()
            elseif path then
                currentDir = trimSlashes(path)
                status = ""
                refreshBrowse()
            end
        elseif key == 97 then -- a
            local path = getSelectedBrowsePath(browseSelected)
            if path and path ~= ".." then
                selectedPath = path
                openActions()
            end
        elseif key == 99 then -- c
            local path = getSelectedBrowsePath(browseSelected)
            if path and path ~= ".." then
                selectedPath = path
                startDestination("copy")
            end
        elseif key == 109 then -- m
            local path = getSelectedBrowsePath(browseSelected)
            if path and path ~= ".." then
                selectedPath = path
                startDestination("move")
            end
        elseif key == 100 then -- d
            local path = getSelectedBrowsePath(browseSelected)
            if path and path ~= ".." then
                selectedPath = path
                confirm("Delete selected folder?")
            end
        elseif key == 114 then -- r
            local path = getSelectedBrowsePath(browseSelected)
            if path and path ~= ".." then
                selectedPath = path
                startText("rename", "New folder name:")
            end
        elseif key == 110 then -- n
            local path = getSelectedBrowsePath(browseSelected)
            if path and path ~= ".." then
                selectedPath = path
                startText("name", "New display name:")
            end
        elseif key == 105 then -- i
            local path = getSelectedBrowsePath(browseSelected)
            if path and path ~= ".." then
                selectedPath = path
                gfx.listClr()
                for _, icon in ipairs(icons) do gfx.listAddItem(icon) end
                gfx.clearScreen()
                gfx.drawText("Choose icon", 4, 24, 1)
                gfx.listDraw()
                mode = "icon"
            end
        end

    elseif mode == "actions" then
        local result = gfx.listHandleKey(key)
        gfx.clearScreen()
        gfx.drawText("Actions: " .. basename(selectedPath), 4, 24, 1)
        gfx.listDraw()
        if result >= 0 then
            if result == 0 then startDestination("copy")
            elseif result == 1 then startDestination("move")
            elseif result == 2 then startText("rename", "New folder name:")
            elseif result == 3 then startText("name", "New display name:")
            elseif result == 4 then
                gfx.listClr()
                for _, icon in ipairs(icons) do gfx.listAddItem(icon) end
                gfx.clearScreen()
                gfx.drawText("Choose icon", 4, 24, 1)
                gfx.listDraw()
                mode = "icon"
            elseif result == 5 then confirm("Delete selected folder?")
            end
        elseif key == 8 then
            mode = "browse"
            refreshBrowse()
        end

    elseif mode == "destination" then
        local result = gfx.fileBrowserHandleKey(key)
        gfx.clearScreen()
        gfx.fileBrowserDraw()

        if result == 1 then
            local destination = gfx.fileBrowserGetSelectedPath()
            local target = trimSlashes(destination .. "/" .. basename(selectedPath))
            if protectsOwn(selectedPath) or isWithin(target, ownDir) then
                status = "Protected: cannot modify App Manager"
            else
                if destinationAction == "copy" then
                    status = storage.copy(selectedPath, target) and "Copied" or "Copy failed"
                else
                    status = storage.move(selectedPath, target) and "Moved" or "Move failed"
                end
            end
            mode = "browse"
            currentDir = ROOT
            refreshBrowse()
        end

    elseif mode == "text" then
        local r = gfx.textInputHandleKey(key)
        if r == 2 then
            mode = "browse"
            refreshBrowse()
        elseif r == 1 then
            local value = gfx.textInputGetVal()
            if value == "" then
                status = "Cancelled: empty value"
            elseif selectedPath == ownDir then
                status = "Protected: cannot modify App Manager"
            elseif textAction == "copy" then
                if protectsOwn(selectedPath) or isWithin(value, ownDir) then
                    status = "Protected destination"
                else
                    status = storage.copy(selectedPath, trimSlashes(value)) and "Copied" or "Copy failed"
                end
            elseif textAction == "move" then
                if protectsOwn(selectedPath) or isWithin(value, ownDir) then
                    status = "Protected destination"
                else
                    status = storage.move(selectedPath, trimSlashes(value)) and "Moved" or "Move failed"
                end
            elseif textAction == "rename" then
                if value:find("/") or value:find("\\") or value == "." or value == ".." then
                    status = "Invalid folder name"
                else
                    local parent = selectedPath:match("^(.*)/[^/]+$") or ROOT
                    local target = parent .. "/" .. value
                    status = protectsOwn(selectedPath) and "Protected: cannot rename this tree"
                        or (storage.move(selectedPath, target) and "Renamed" or "Rename failed")
                end
            elseif textAction == "name" then
                if protectsOwn(selectedPath) then
                    status = "Protected: cannot change App Manager"
                else
                    status = updateManifest(selectedPath, "name", value) and "Name changed" or "Name update failed"
                end
            end
            mode = "browse"
            refreshBrowse()
        else
            gfx.clearScreen()
            gfx.drawText("App Manager", 4, 24, 1)
            gfx.textInputDraw()
        end

    elseif mode == "confirm" then
        if key == 13 or key == 121 then
            if confirmAction == "Delete selected folder?" then
                if protectsOwn(selectedPath) then
                    status = "Protected: cannot delete App Manager"
                else
                    status = storage.delete(selectedPath) and "Deleted" or "Delete failed"
                end
            end
            mode = "browse"
            refreshBrowse()
        elseif key == 8 or key == 110 or key == 27 then
            mode = "browse"
            refreshBrowse()
        end

    elseif mode == "icon" then
        local result = gfx.listHandleKey(key)
        gfx.clearScreen()
        gfx.drawText("Choose icon", 4, 24, 1)
        gfx.listDraw()
        if result >= 0 then
            local icon = icons[result + 1]
            if protectsOwn(selectedPath) then
                status = "Protected: cannot change App Manager"
            else
                status = updateManifest(selectedPath, "icon", icon) and "Icon changed" or "Icon update failed"
            end
            mode = "browse"
            refreshBrowse()
        elseif key == 8 then
            mode = "browse"
            refreshBrowse()
        end
    end
end

-- Managed by mbinder.desktop's Hyprland integration.
local integration = {}
local monitorRule = hl.monitor
local baseRules = {}
local currentRules = {}
local sequence = 0
local profile = "home"

local maxFileSize = 128 * 1024
local noSuchFile = 2
local stateHome = os.getenv("XDG_STATE_HOME")
if not stateHome or stateHome == "" then
    stateHome = os.getenv("HOME") .. "/.local/state"
end
local stateDirectory = stateHome .. "/monitorprofile"

local function decodeHex(value)
    if #value % 2 ~= 0 or #value > 1024 or not value:match("^[0-9a-fA-F]*$") then
        return nil
    end
    local decoded = value:gsub("..", function(byte)
        return string.char(tonumber(byte, 16))
    end)
    if not decoded:find("%c") then
        return decoded
    end
end

local function decodeRows(text)
    local header = "mbinder.desktop 1\n"
    if type(text) ~= "string" or #text > maxFileSize or text:sub(1, #header) ~= header then
        return nil, "Ungültige Monitorprofildatei"
    end

    local rows, identities = {}, {}
    for line in text:sub(#header + 1):gmatch("[^\n]+") do
        local name, descriptionHex, serialHex, mode, x, y = line:match("^([^\t]+)\t([^\t]*)\t([^\t]*)\t([^\t]+)\t([%-]?%d+)\t([%-]?%d+)$")
        if not name or #name > 64 or not name:match("^[%w][%w_.%-]*$") or #rows >= 256 then
            return nil, "Ungültiger Monitoreintrag"
        end
        local description, serial = decodeHex(descriptionHex), decodeHex(serialHex)
        local width, height, refresh = mode:match("^(%d+)x(%d+)@(%d+%.?%d*)$")
        x, y = tonumber(x), tonumber(y)
        width, height, refresh = tonumber(width), tonumber(height), tonumber(refresh)
        if not description or not serial or not width or width < 1 or width > 65535
            or height < 1 or height > 65535 or refresh <= 0 or refresh > 10000
            or math.abs(x) > 10000000 or math.abs(y) > 10000000 then
            return nil, "Ungültiger Anzeigemodus oder ungültige Monitorposition"
        end
        local identity = name .. "\t" .. description .. "\t" .. serial
        if identities[identity] then
            return nil, "Doppelter Monitoreintrag"
        end
        identities[identity] = true
        rows[#rows + 1] = { name = name, description = description, serial = serial, mode = mode, x = x, y = y }
    end
    return rows
end

local function readState(name, limit)
    local file, _, errorCode = io.open(stateDirectory .. "/" .. name, "r")
    if not file then
        return nil, errorCode == noSuchFile
    end
    local content = file:read(limit + 1) or ""
    file:close()
    return content
end

local function recordRule(rules, rule)
    local fields = rules[rule.output] and rules[rule.output].fields or {}
    for key, value in pairs(rule) do
        fields[key] = value
    end
    sequence = sequence + 1
    rules[rule.output] = { fields = fields, sequence = sequence }
end

local function descriptionPrefix(output)
    return output:match("^desc:%s*(.-)%s*$")
end

local function ruleFor(rules, name, description)
    local matched
    for output, rule in pairs(rules) do
        local prefix = descriptionPrefix(output)
        if (output == name or (prefix and description:sub(1, #prefix) == prefix))
            and (not matched or rule.sequence > matched.sequence) then
            matched = rule
        end
    end
    return matched and matched.fields or (name and rules[""] and rules[""].fields)
end

local function position(row)
    return string.format("%dx%d", row.x, row.y)
end

local function prepareRule(row, output, existing, live)
    local rule = { output = output, mode = row.mode, position = position(row) }
    if existing and existing.output ~= output then
        -- Hyprland inherits prior fields only when the selector stays identical.
        for key, value in pairs(existing) do
            if rule[key] == nil then
                rule[key] = value
            end
        end
    end
    if live and (not existing or existing.output ~= output) then
        rule.scale = live.scale
        rule.transform = live.transform
    end
    return rule
end

local function registerRule(rule)
    monitorRule(rule)
    recordRule(currentRules, rule)
end

local function permitsLayout(rule)
    return not rule or (not rule.disabled and (not rule.mirror or rule.mirror == ""))
end

local function matchesAnotherDisplay(prefix, display, displays)
    for _, other in ipairs(displays) do
        if other ~= display and other.description:sub(1, #prefix) == prefix then
            return true
        end
    end
    return false
end

local function canGenerateDescription(description)
    for output in pairs(baseRules) do
        local prefix = descriptionPrefix(output)
        if prefix and #prefix > #description and prefix:sub(1, #description) == description then
            return false
        end
    end
    return true
end

local function preserveDescriptionPriority()
    local original, generated = {}, {}
    for output in pairs(currentRules) do
        if descriptionPrefix(output) then
            local selectors = baseRules[output] and original or generated
            selectors[#selectors + 1] = output
        end
    end

    -- A display described in the user's configuration may later reuse a connector from another display.
    table.sort(original, function(first, second) return baseRules[first].sequence < baseRules[second].sequence end)
    table.sort(generated, function(first, second)
        if #first == #second then
            return first < second
        end
        return #first < #second
    end)
    for _, selectors in ipairs({ original, generated }) do
        for _, output in ipairs(selectors) do
            registerRule({ output = output })
        end
    end
end

local function applyStored(rows)
    local byDescription, byConnector = {}, {}
    for _, row in ipairs(rows) do
        byDescription[row.description] = (byDescription[row.description] or 0) + 1
        byConnector[row.name] = (byConnector[row.name] or 0) + 1
    end
    local connectorRules, connectorMatches, descriptionRules = {}, {}, {}
    for _, row in ipairs(rows) do
        local existing = ruleFor(baseRules, row.name, row.description)
        local described = ruleFor(baseRules, nil, row.description)
        local prefix = existing and descriptionPrefix(existing.output)
        local output
        if prefix and not matchesAnotherDisplay(prefix, row, rows) then
            output = existing.output
        elseif row.description ~= "" and byDescription[row.description] == 1
            and canGenerateDescription(row.description)
            and not matchesAnotherDisplay(row.description, row, rows)
            and (described or (row.serial ~= "" and row.description:sub(-#row.serial) == row.serial) or byConnector[row.name] > 1) then
            output = "desc:" .. row.description
        else
            output = row.name
        end

        if permitsLayout(existing) and permitsLayout(described) then
            local rule = prepareRule(row, output, existing)
            if output:sub(1, 5) == "desc:" then
                descriptionRules[#descriptionRules + 1] = rule
            else
                connectorRules[#connectorRules + 1] = rule
                connectorMatches[output] = (connectorMatches[output] or 0) + 1
            end
        end
    end

    for _, rule in ipairs(connectorRules) do
        if connectorMatches[rule.output] == 1 then
            registerRule(rule)
        end
    end
    for _, rule in ipairs(descriptionRules) do
        registerRule(rule)
    end
    if #connectorRules > 0 or #descriptionRules > 0 then
        preserveDescriptionPriority()
    end
end

function integration.capture()
    hl.monitor = function(rule)
        if type(rule) == "table" and type(rule.output) == "string" then
            recordRule(baseRules, rule)
            recordRule(currentRules, rule)
        end
        return monitorRule(rule)
    end
end

function integration.start()
    hl.monitor = monitorRule
    local selected = (readState("aktiv", 64) or ""):match("^[^\n]+")
    profile = (selected == "work" or selected == "arbeit") and "work" or "home"
    local stored, missing = readState("mbinder.desktop-" .. profile .. ".tsv", maxFileSize)
    if missing and profile == "work" then
        stored = readState("mbinder.desktop-arbeit.tsv", maxFileSize)
    end
    if stored then
        local rows, reason = decodeRows(stored)
        if rows then
            applyStored(rows)
        else
            io.stderr:write("mbinder.desktop: " .. reason .. "\n")
        end
    end
end

function integration.preview(text)
    local rows, reason = decodeRows(text)
    if not rows then
        error(reason)
    end
    local active = hl.get_monitors()
    local prepared, selectors = {}, {}
    for _, row in ipairs(rows) do
        local live
        for _, monitor in ipairs(active) do
            if monitor.name == row.name and monitor.description == row.description and monitor.serial == row.serial then
                live = monitor
                break
            end
        end
        local existing = ruleFor(currentRules, row.name, row.description)
        local base = ruleFor(baseRules, row.name, row.description)
        local described = ruleFor(baseRules, nil, row.description)
        if not live or live.is_mirror or not permitsLayout(existing) or not permitsLayout(base) or not permitsLayout(described) then
            error("Monitor nicht als eigene Anzeige aktiv: " .. row.name)
        end
        local output = existing and existing.output ~= "" and existing.output or row.name
        local prefix = descriptionPrefix(output)
        local shadowedConnector = not prefix and described and descriptionPrefix(described.output)
        if shadowedConnector or (prefix and matchesAnotherDisplay(prefix, live, active)) then
            if row.description == "" or not canGenerateDescription(row.description)
                or matchesAnotherDisplay(row.description, live, active) then
                error("Monitorregel ist nicht eindeutig: " .. row.name)
            end
            output = "desc:" .. row.description
        end
        if selectors[output] then
            error("Monitorregel ist nicht eindeutig: " .. row.name)
        end
        selectors[output] = true
        prepared[#prepared + 1] = prepareRule(row, output, existing, live)
    end

    for _, rule in ipairs(prepared) do
        registerRule(rule)
    end
    if #prepared > 0 then
        preserveDescriptionPriority()
    end
end

mbinder_desktop = integration
return integration

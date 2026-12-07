-- Managed by mbinder.desktop's Hyprland integration.
local integration = {}
local monitorRule = hl.monitor
local baseRules = {}
local currentRules = {}
local sequence = 0
local profile = "home"

local maxFileSize = 128 * 1024
local managedLimit = 4 * 1024 * 1024
local noSuchFile = 2
local stateHome = os.getenv("XDG_STATE_HOME")
if not stateHome or stateHome == "" then
    stateHome = os.getenv("HOME") .. "/.local/state"
end
local stateDirectory = stateHome .. "/monitorprofile"
local managedDirectory = stateHome .. "/mbinder.desktop"
local previewToken = ""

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

local function readState(name, limit, directory)
    local file, _, errorCode = io.open((directory or stateDirectory) .. "/" .. name, "r")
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

local function legacyStart()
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

local function fields(line)
    local result = {}
    for field in (line .. "\t"):gmatch("(.-)\t") do
        result[#result + 1] = field
    end
    return result
end

local function validId(id)
    return #id <= 64 and id:match("^[a-z0-9][a-z0-9%-]*$")
end

local function integer(text, minimum, maximum)
    local value = text:match("^%-?%d+$") and tonumber(text)
    if value and value >= minimum and value <= maximum then
        return value
    end
end

local function managedRow(parts)
    local name, description, serial = parts[3], decodeHex(parts[4]), decodeHex(parts[5])
    local mode, active = parts[7], parts[12]
    local x, y = integer(parts[8], -10000000, 10000000), integer(parts[9], -10000000, 10000000)
    local scale, transform = tonumber(parts[10]), integer(parts[11], 0, 7)
    local width, height, refresh = mode:match("^([1-9]%d*)x([1-9]%d*)@(%d+%.?%d*)$")
    width, height, refresh = tonumber(width), tonumber(height), tonumber(refresh)
    if #name > 64 or not name:match("^[%w][%w_.%-]*$") or not description or not serial or not decodeHex(parts[6])
        or (active ~= "0" and active ~= "1") or not x or not y or not scale or scale < 0.1 or scale > 20 or not transform then
        return nil
    end
    if (active == "1" or mode ~= "") and (not width or width > 65535 or height > 65535 or refresh <= 0 or refresh >= 10000) then
        return nil
    end
    return { name = name, description = description, serial = serial, mode = mode, width = width, height = height,
        refresh = refresh, x = x, y = y, scale = scale, transform = transform, disabled = active == "0" }
end

local function decodeManaged(text)
    local header = "mbinder.desktop profiles 1\n"
    if type(text) ~= "string" or #text > managedLimit or text:sub(1, #header) ~= header or text:sub(-1) ~= "\n" then
        return nil
    end
    local active
    local profiles, identities = { [""] = {} }, {}
    for line in text:sub(#header + 1):gmatch("([^\n]*)\n") do
        local parts = fields(line)
        local kind, id = parts[1], parts[2]
        if not active and kind == "active" and #parts == 2 and (id == "" or validId(id)) then
            active = id
        elseif active and kind == "profile" and #parts == 3 and validId(id) and not profiles[id] then
            local label = decodeHex(parts[3])
            if not label or label == "" then
                return nil
            end
            profiles[id] = {}
        elseif active and kind == "output" and #parts == 13 and profiles[id] then
            local row = managedRow(parts)
            local identity = table.concat(parts, "\t", 2, 5)
            if not row or identities[identity] then
                return nil
            end
            identities[identity] = true
            profiles[id][#profiles[id] + 1] = row
        else
            return nil
        end
    end
    return active and profiles[active]
end

local function pendingProfile(includeExpired)
    local header = "mbinder.desktop preview 1\n"
    local text = readState("preview.tsv", managedLimit + 256, managedDirectory)
    if not text or #text > managedLimit + 256 or text:sub(1, #header) ~= header then
        return nil
    end
    local instance, expiry, token, body = text:sub(#header + 1):match("^([%w_%-]+)\t(%d+)\t([0-9a-f]+)\n(.*)$")
    expiry = tonumber(expiry)
    local now = os.time()
    if not instance or instance ~= os.getenv("HYPRLAND_INSTANCE_SIGNATURE") or not expiry or #token ~= 32
        or expiry > now + 30 or (not includeExpired and expiry <= now) then
        return nil
    end
    local rows = decodeManaged(body)
    if rows then
        return rows, token, expiry
    end
end

local function physicalMonitor(monitor)
    return monitor.name ~= "FALLBACK" and not monitor.name:match("^HEADLESS%-") and not monitor.is_mirror
end

local function sameMonitor(first, second)
    return first.description == second.description and first.serial == second.serial
end

local function matchMonitor(row, rows, monitors)
    local strong = row.serial ~= "" and row.description ~= ""
    if strong then
        for _, other in ipairs(rows) do
            if other ~= row and sameMonitor(row, other) then
                return nil
            end
        end
    end

    local match
    for _, monitor in ipairs(monitors) do
        if physicalMonitor(monitor) and sameMonitor(row, monitor) and (strong or row.name == monitor.name) then
            if match then
                return nil
            end
            match = monitor
        end
    end
    return match
end

local function supportsMode(row, monitor)
    if row.disabled then
        return true
    end
    local function matchingMode(mode)
        return mode.width == row.width and mode.height == row.height and math.abs(mode.refresh_rate - row.refresh) <= 0.006
    end
    local width, height = row.width / row.scale, row.height / row.scale
    if math.abs(width - math.floor(width + 0.5)) >= 0.001 or math.abs(height - math.floor(height + 0.5)) >= 0.001 then
        return false
    end
    if monitor.refresh_rate and matchingMode(monitor) then
        return true
    end
    for _, mode in ipairs(monitor.available_modes or {}) do
        if matchingMode(mode) then
            return true
        end
    end
    return false
end

local function managedRule(row, monitor, monitors)
    local existing = ruleFor(baseRules, monitor.name, monitor.description)
    local described = ruleFor(baseRules, nil, monitor.description)
    if not permitsLayout(existing) or not permitsLayout(described) then
        return nil
    end
    local output = existing and existing.output ~= "" and existing.output or monitor.name
    local prefix = descriptionPrefix(output)
    if prefix and not matchesAnotherDisplay(prefix, monitor, monitors) then
        -- Reuse the same selector to keep all of its other monitor options.
    elseif monitor.description ~= "" and canGenerateDescription(monitor.description)
        and not matchesAnotherDisplay(monitor.description, monitor, monitors) then
        output = "desc:" .. monitor.description
    elseif prefix or described then
        return nil
    end
    local rule = prepareRule(row, output, existing)
    rule.disabled = row.disabled
    if row.disabled then
        rule.mode, rule.position = nil, nil
    else
        rule.scale, rule.transform = row.scale, row.transform
    end
    return rule
end

local function applyManaged(rows, monitors)
    local proposals, collisions = {}, {}
    for _, row in ipairs(rows) do
        local monitor = matchMonitor(row, rows, monitors)
        if monitor and supportsMode(row, monitor) then
            if proposals[monitor.name] then
                collisions[monitor.name] = true
            end
            local rule = managedRule(row, monitor, monitors)
            if rule then
                proposals[monitor.name] = rule
            end
        end
    end
    local turnOff = {}
    local applied = false
    for name, rule in pairs(proposals) do
        if not collisions[name] then
            if rule.disabled then
                turnOff[name] = rule
            else
                registerRule(rule)
                applied = true
            end
        end
    end
    if applied then
        preserveDescriptionPriority()
    end
    if not next(turnOff) then
        return
    end

    local initialMonitors = {}
    for _, monitor in ipairs(monitors) do
        initialMonitors[monitor.name] = { description = monitor.description, serial = monitor.serial }
    end
    local function removeOutputs(remainingTries)
        local ready
        local current = hl.get_monitors({ all = true })
        for _, monitor in ipairs(current) do
            if physicalMonitor(monitor) and not turnOff[monitor.name] and monitor.enabled and monitor.dpms_status ~= false then
                ready = true
                break
            end
        end
        if ready then
            for _, monitor in ipairs(current) do
                local rule = turnOff[monitor.name]
                if rule and sameMonitor(initialMonitors[monitor.name], monitor) then
                    registerRule(rule)
                end
            end
            preserveDescriptionPriority()
        elseif remainingTries > 0 and hl.timer then
            hl.timer(function() removeOutputs(remainingTries - 1) end, { timeout = 120, type = "oneshot" })
        end
    end
    -- Let the compositor finish enabling another display before removing an output.
    if hl.timer then
        hl.timer(function() removeOutputs(5) end, { timeout = 120, type = "oneshot" })
    else
        removeOutputs(0)
    end
end

local function topology(monitors)
    local keys = {}
    for _, monitor in ipairs(monitors) do
        if monitor.name ~= "FALLBACK" then
            keys[#keys + 1] = monitor.name .. "\t" .. monitor.description .. "\t" .. monitor.serial
        end
    end
    table.sort(keys)
    return table.concat(keys, "\n")
end

local function watchManaged(monitors, token, expiry)
    if not (hl.on and hl.timer and hl.dsp and hl.dsp.reload_config) then
        return
    end
    local initialTopology = topology(monitors)
    local waiting = false
    local function checkTopology()
        if waiting then
            return
        end
        waiting = true
        hl.timer(function()
            waiting = false
            if topology(hl.get_monitors({ all = true })) ~= initialTopology then
                hl.dispatch(hl.dsp.reload_config())
            end
        end, { timeout = 180, type = "oneshot" })
    end
    hl.on("hyprland.start", checkTopology)
    hl.on("monitor.added", checkTopology)
    hl.on("monitor.removed", checkTopology)
    if token then
        -- A worker crash must not leave the staged layout in the compositor.
        hl.timer(function()
            local _, current = pendingProfile(true)
            if current == token then
                hl.dispatch(hl.dsp.reload_config())
            end
        end, { timeout = math.max(1, expiry - os.time() + 1) * 1000, type = "oneshot" })
    end
end

function integration.preview_token()
    return previewToken
end

function integration.start(shortcut)
    hl.monitor = monitorRule
    if shortcut == "mbinder.desktop --next-profile" then
        hl.bind("SUPER + ALT + P", hl.dsp.exec_cmd(shortcut), { description = "Monitorprofil wechseln" })
    end
    local pending, token, expiry = pendingProfile(false)
    local stored, missing = readState("profiles.tsv", managedLimit, managedDirectory)
    if not pending and missing then
        return legacyStart()
    end

    local rows = pending or decodeManaged(stored)
    if not rows then
        io.stderr:write("mbinder.desktop: Ungültige Monitorprofildatei\n")
        return
    end
    previewToken = token or ""
    local monitors = hl.get_monitors({ all = true })
    if #rows > 0 then
        applyManaged(rows, monitors)
    end
    watchManaged(monitors, token, expiry)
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

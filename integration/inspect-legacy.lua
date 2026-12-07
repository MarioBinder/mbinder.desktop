local source, kind, profile = ...
local file = assert(io.open(source, "r"))
local content = file:read(65537) or ""
file:close()
assert(#content <= 65536, "Lua configuration is too large to import")

local rules, bindings = {}, 0
local knownFields = {
    output = true, mode = true, position = true, scale = true, transform = true, disabled = true,
}
local fakeHome = "/legacy-home"
local fakeState = fakeHome .. "/.local/state"

local function displayRule(rule)
    assert(type(rule) == "table" and type(rule.output) == "string", "Invalid monitor rule")
    if kind == "profile" then
        for field in pairs(rule) do
            assert(knownFields[field], "Unsupported profile monitor field: " .. tostring(field))
        end
    end
    local function field(name, firstType, secondType)
        local value = rule[name]
        assert(value == nil or type(value) == firstType or type(value) == secondType,
            "Invalid monitor field: " .. name)
        if type(value) == "boolean" then
            return value and "1" or "0"
        end
        value = value == nil and "" or tostring(value)
        assert(#value <= 512 and not value:find("%c"), "Unexpected characters in monitor field: " .. name)
        return value
    end
    assert(#rules < 256, "Too many monitor rules to import")
    rules[#rules + 1] = table.concat({
        field("output", "string"), field("mode", "string"), field("position", "string"),
        field("scale", "number", "string"), field("transform", "number"), field("disabled", "boolean"),
    }, "\t")
end

local function bind(key, _, command)
    assert(kind == "profile" and key:lower():gsub("%s", "") == "super+alt+p"
        and command == fakeHome .. "/.local/bin/monitorprofil toggle", "Unsupported legacy binding")
    bindings = bindings + 1
    assert(bindings == 1, "Multiple legacy bindings")
end

local environment = {
    ipairs = ipairs, pairs = pairs, tonumber = tonumber, tostring = tostring, type = type,
    hl = { monitor = displayRule, env = function()
        assert(kind == "base", "Profile attempts to modify the environment")
    end },
    o = { bind = bind, rebind = bind, shell_quote = function(value) return value end },
    os = { getenv = function(name)
        if name == "HOME" then
            return fakeHome
        end
        if name == "XDG_STATE_HOME" then
            return fakeState
        end
    end },
    io = { open = function(path, mode)
        assert(path == fakeState .. "/monitorprofile/aktiv" and mode == "r", "Unsupported legacy file access")
        return { read = function(_, format)
            assert(format == "*l" or format == "l", "Unsupported legacy read format")
            return profile
        end, close = function() end }
    end },
}
environment._G = environment

local chunk = assert(load(content, "@" .. source, "t", environment))
debug.sethook(function() error("Legacy configuration exceeds its instruction limit", 0) end, "", 100000)
local success, errorMessage = pcall(chunk)
debug.sethook()
assert(success, errorMessage)
assert(kind ~= "profile" or bindings == 1, "Legacy shortcut was not found")

for _, rule in ipairs(rules) do
    print(rule)
end

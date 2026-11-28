local Profiles = {}

local function valid(name)
    return type(name) == "string" and #name <= 32 and name:match("^[A-Za-z0-9_-]+$") ~= nil
end

local function filename(name)
    return name == "default" and "enabled-workspaces" or "enabled-workspaces." .. name
end

local function read(directory, name)
    if not directory then return nil, true end
    local file, _, errno = io.open(directory .. "/" .. name, "r")
    if not file then return nil, errno == 2 end
    local data = file:read("a")
    file:close()
    return data, data ~= nil
end

local function decode(data)
    local keys = {}
    for line in (data or ""):gmatch("[^\n]+") do
        if #line % 2 == 0 and line:match("^%x+$") then
            local key = line:gsub("..", function(byte) return string.char(tonumber(byte, 16)) end)
            if not key:find("%z") and
                (key:match("^%d+$") or key:match("^name:.+$") or key:match("^special:.+$")) then
                keys[key] = true
            end
        end
    end
    return keys
end

function Profiles.open(directory, write, hex)
    local marker = read(directory, "active-profile")
    local name = marker and marker:gsub("\n$", "")
    if not valid(name) then name = "default" end
    local data, readable = read(directory, filename(name))
    local profile = { name = name, keys = decode(data) }

    local function save(name, keys)
        local lines = {}
        for key in pairs(keys) do lines[#lines + 1] = hex(key) .. "\n" end
        table.sort(lines)
        return write(filename(name), table.concat(lines))
    end

    function profile.switch(target)
        if not valid(target) then return false end
        if target == profile.name then return true end
        local stored, ok = read(directory, filename(target))
        if not ok then return false end
        local keys
        if stored or target == "default" then
            keys = decode(stored)
        else
            keys = profile.keys
            if not readable or not save(target, keys) then return false end
        end
        if not write("active-profile", target .. "\n") then return false end
        profile.name, profile.keys, readable = target, keys, true
        return true
    end

    function profile.toggle(key)
        if not readable then return false end
        local previous = profile.keys[key]
        profile.keys[key] = not previous and true or nil
        if save(profile.name, profile.keys) then return true end
        profile.keys[key] = previous
        return false
    end

    return profile
end

return Profiles

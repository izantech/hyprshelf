#!/bin/sh
set -eu

test_home=$(mktemp -d)
trap 'rm -rf -- "$test_home"' EXIT
HOME=$test_home XDG_STATE_HOME=relative lua - <<'LUA'
local workspace = { id = 4, addressable_name = "4", tiled_layout = "dwindle" }
local active = { active_workspace = workspace }
local listeners = {}
local disabled, enabled = 0, 0
hl = {
    window_rule = function() end,
    workspace_rule = function(rule)
        assert(rule.workspace == "4\t")
        enabled = enabled + 1
        return { set_enabled = function(_, value)
            if not value then disabled = disabled + 1 end
        end }
    end,
    layout = { register = function() end },
    on = function(name, callback) listeners[name] = callback end,
    timer = function(callback) callback() end,
    get_workspaces = function() return { workspace } end,
    get_active_monitor = function() return active end,
    get_active_window = function() end,
}

local directory = os.getenv("HOME") .. "/.local/state/hyprshelf/"
local filename = directory .. "enabled-workspaces"
local function read(name)
    local file = assert(io.open(directory .. name, "r"))
    local data = file:read("a")
    file:close()
    return data
end

local shelf = dofile("hyprshelf.lua")
shelf.toggle()
assert(read("enabled-workspaces") == "34\n" and enabled == 1)
workspace.tiled_layout = "lua:hyprshelf"
assert(shelf.strip_size(175) and read("34.size") == "175")
assert(shelf.collapse_empty(true) and read("34.collapse") == "1")
assert(not shelf.strip_size(math.huge) and read("34.size") == "175")
assert(not shelf.collapse_empty("false") and read("34.collapse") == "1")
assert(shelf.strip_size() and read("34.size") == "auto")
assert(shelf.collapse_empty(false) and read("34.collapse") == "0")
workspace.tiled_layout = "dwindle"
local rename = os.rename
os.rename = function() return nil end
assert(not pcall(shelf.toggle))
os.rename = rename
assert(read("enabled-workspaces") == "34\n" and disabled == 0)

local file = assert(io.open(filename, "a"))
file:write("bad data\n6e616d653a67616d696e67\n")
file:close()
listeners["config.unload"]()
package.loaded.hyprshelf = nil
shelf = dofile("hyprshelf.lua")
assert(enabled == 2)
listeners["workspace.created"]()
assert(enabled == 2)
shelf.toggle()
assert(read("enabled-workspaces") == "6e616d653a67616d696e67\n" and disabled == 2)
assert(shelf.profile() == "default")
for _, invalid in ipairs({ "", "bad/name", "a.b", "a b", "é", "bad\0name", string.rep("a", 33), false, 4, {} }) do
    assert(shelf.profile(invalid) == false)
end
assert(shelf.profile(nil) == false)
assert(shelf.profile("Work_1"))
assert(read("active-profile") == "Work_1\n")
assert(read("enabled-workspaces.Work_1") == read("enabled-workspaces"))
shelf.toggle()
assert(read("enabled-workspaces.Work_1") == "34\n6e616d653a67616d696e67\n")
assert(read("enabled-workspaces") == "6e616d653a67616d696e67\n")
os.rename = function() return nil end
assert(shelf.profile("Work_1"))
assert(not shelf.profile("default"))
assert(not shelf.profile("new"))
assert(shelf.profile() == "Work_1")
os.rename = rename
local empty = assert(io.open(directory .. "enabled-workspaces.empty", "w"))
empty:close()
assert(shelf.profile("empty"))
assert(read("enabled-workspaces.empty") == "")
assert(shelf.profile("Work_1"))
listeners["config.unload"]()
package.loaded.hyprshelf = nil
shelf = dofile("hyprshelf.lua")
assert(shelf.profile() == "Work_1")
assert(shelf.profile("default"))
assert(shelf.profile("Work_1"))

local profiles = dofile("shelf/profiles.lua")
local fresh = profiles.open(directory .. "missing", function() return true end, function(key) return key end)
assert(fresh.switch("first") and fresh.toggle("4"))
assert(fresh.switch("default") and not next(fresh.keys))
print("Shelf preferences tests passed")
LUA

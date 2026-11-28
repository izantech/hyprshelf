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
local function read_state()
    local file = assert(io.open(filename, "r"))
    local data = file:read("*a")
    file:close()
    return data
end

local shelf = dofile("hyprshelf.lua")
shelf.toggle()
assert(read_state() == "34\n" and enabled == 1)
local rename = os.rename
os.rename = function() return nil end
assert(not pcall(shelf.toggle))
os.rename = rename
assert(read_state() == "34\n" and disabled == 0)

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
assert(read_state() == "6e616d653a67616d696e67\n" and disabled == 2)
print("Shelf preferences tests passed")
LUA

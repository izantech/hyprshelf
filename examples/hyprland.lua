local shelf
if os.getenv("HYPRSHELF_PREVIEWS") == "1" then
    local directory = debug.getinfo(1, "S").source:match("^@(.*/)")
    hl.plugin.load(directory .. "../native/hyprshelf.so")
else
    shelf = require("../hyprshelf.lua")
end

hl.monitor({ output = "", mode = "preferred", position = "auto", scale = 1 })
hl.config({
    general = { layout = "dwindle" },
    animations = { enabled = false },
    input = { resolve_binds_by_sym = true },
})

hl.window_rule({
    name = "shelf-demo-start-tiled",
    match = { class = "hyprshelf-demo" },
    suppress_event = "maximize",
})

hl.on("hyprland.start", function()
    for _, title in ipairs({ "A", "B", "C" }) do
        hl.exec_cmd("kitty --class hyprshelf-demo --start-as normal --title Shelf-" .. title .. " env 'PS1=Shelf-" .. title .. " $ ' bash --norc -i")
    end
end)

local function action(name, argument)
    return function()
        local actions = shelf or hl.plugin.hyprshelf
        actions[name](argument)
    end
end

hl.bind("CTRL + ALT + S", action("toggle"))
if not shelf then hl.bind("F3", action("overview")) end
hl.bind("CTRL + mouse:272", action("join"), { non_consuming = true })
hl.bind("SUPER + J", hl.dsp.layout("togglesplit"))
hl.bind("F9", hl.dsp.layout("togglesplit"))
hl.bind("CTRL + ALT + G", action("split"))
hl.bind("CTRL + ALT + H", action("shelve"))
hl.bind("CTRL + ALT + Z", action("undo"))
for index = 1, 9 do
    hl.bind("SUPER + ALT + " .. index, action("activate", index))
end
hl.bind("CTRL + ALT + Return", hl.dsp.exec_cmd("kitty"))
hl.bind("CTRL + ALT + Escape", hl.dsp.exit())

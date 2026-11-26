# Setup and controls

## Install with HyprPM

HyprShelf targets **Hyprland 0.57.2**, revision `11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947`. Install the HyprPM build dependencies, GCC 15 or newer, make, pkg-config, Lua 5.5 and libeis development files. HyprPM prepares matching Hyprland headers and may prompt for administrator authentication when installing headers or updating its cache. [HyprPM documentation](https://wiki.hypr.land/Hyprland-Plugins/Using-Plugins/)

Git needs read access to the repository while it is private. Configure your Git credentials before running `hyprpm add`.

```sh
hyprpm update
hyprpm add https://github.com/izantech/hyprshelf
hyprpm enable hyprshelf
hyprpm reload
```

Add these bindings to your Hyprland Lua configuration. The callbacks look up the plugin when a binding is triggered so they can be registered before HyprPM loads it.

```lua
hl.bind("CTRL + ALT + S", function() hl.plugin.hyprshelf.toggle() end)
hl.bind("CTRL + mouse:272", function() hl.plugin.hyprshelf.join() end, { non_consuming = true })
hl.bind("CTRL + ALT + G", function() hl.plugin.hyprshelf.split() end)
hl.bind("CTRL + ALT + H", function() hl.plugin.hyprshelf.shelve() end)
```

Toggle Shelf on a regular workspace. Joining or splitting acts on the card under the pointer. Shelving acts on the focused stage member. Newly opened tiled windows take the stage. Floating and pinned windows retain their normal behavior.

If your configuration already runs `hyprpm reload` at startup, it will load HyprShelf along with your other enabled plugins. Otherwise, add this hook.

```lua
hl.on("hyprland.start", function()
    hl.exec_cmd("hyprpm reload")
end)
```

Run `hyprpm update` to refresh managed plugins. Loading or unloading a plugin reloads the configuration. Toggle Shelf again on the workspaces where you want it active.

## Build from a checkout

Build from the checkout with the dependencies above and matching Hyprland development headers.

```sh
make -C native
```

To test the compiled plugin, add its absolute path to your test configuration and use the same plugin bindings as above.

```lua
hl.plugin.load("/absolute/path/to/hyprshelf/native/hyprshelf.so")
```

To try the local build in the demo, add `HYPRSHELF_PREVIEWS=1` to the environment of the [nested launch command](../README.md#try-the-demo).

## Use the Lua layout directly

Load the layout using the absolute path to the checkout. This mode provides the layout and card selection using resized application windows.

```lua
local shelf = require("/absolute/path/to/hyprshelf/hyprshelf.lua")
hl.bind("CTRL + ALT + S", shelf.toggle)
hl.bind("CTRL + mouse:272", shelf.join, { non_consuming = true })
hl.bind("CTRL + ALT + G", shelf.split)
hl.bind("CTRL + ALT + H", shelf.shelve)
```

## Mouse gestures with the plugin

- Drag a card onto the stage to join its group, or along the strip to change its position.
- Drag a stage member onto the strip using Hyprland's window-move binding (commonly **Super+left drag**) or a Wayland title bar that requests a window move.
- Use the compositor's window-resize binding (commonly **Super+right drag**) to move the shared boundary nearest the pressed corner of a grouped pane.

The drag silhouette follows the pointer. The other windows move aside to show the proposed result. Release over a valid target to apply it.

[Documentation index](README.md)

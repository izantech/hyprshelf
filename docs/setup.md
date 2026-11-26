# Setup and controls

Load the layout in your Hyprland Lua configuration using the absolute path to your checkout. These example bindings can be changed to fit your desktop.

```lua
local shelf = require("/absolute/path/to/hyprshelf/hyprshelf.lua")
hl.bind("CTRL + ALT + S", shelf.toggle)
hl.bind("CTRL + mouse:272", shelf.join, { non_consuming = true })
hl.bind("CTRL + ALT + G", shelf.split)
hl.bind("CTRL + ALT + H", shelf.shelve)
```

Toggle Shelf on a regular workspace. Joining or splitting acts on the card under the pointer. Shelving acts on the focused stage member. Newly opened tiled windows take the stage. Floating and pinned windows retain their normal behavior.

## Enable native previews

The plugin targets **Hyprland 0.57.2**, revision `11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947`. Build from the checkout with a C++23 compiler, make, pkg-config, matching Hyprland development headers, Lua 5.5 and libeis development files.

```sh
make -C native
```

Add the compiled plugin to your Hyprland Lua configuration.

```lua
hl.plugin.load("/absolute/path/to/hyprshelf/native/hyprshelf.so")
```

To try the local build in the demo instead, add `HYPRSHELF_PREVIEWS=1` to the environment of the [nested launch command](../README.md#try-the-demo). Loading or unloading a plugin triggers a configuration reload. Toggle Shelf again on the workspaces where you want it active.

## Mouse gestures with the plugin

- Drag a card onto the stage to join its group, or along the strip to change its position.
- Drag a stage member onto the strip using Hyprland's window-move binding (commonly **Super+left drag**) or a Wayland title bar that requests a window move.
- Use the compositor's window-resize binding (commonly **Super+right drag**) to move the shared boundary nearest the pressed corner of a grouped pane.

The drag silhouette follows the pointer. The other windows move aside to show the proposed result. Release over a valid target to apply it.

[Documentation index](README.md)

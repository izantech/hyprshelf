# Setup and controls

## Install with HyprPM

HyprShelf targets **Hyprland 0.57.2**, revision `11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947`. Install the HyprPM build dependencies, GCC 15 or newer, make, pkg-config, the development files for Lua 5.5, libeis, GTK 3 and GIO (including gio-unix). HyprPM prepares matching Hyprland headers and may prompt for administrator authentication when installing headers or updating its cache. [HyprPM documentation](https://wiki.hypr.land/Hyprland-Plugins/Using-Plugins/)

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

Toggle Shelf on the current workspace, including a visible special workspace. Joining or splitting acts on the card under the pointer. Shelving acts on the focused stage member. Newly opened tiled windows take the stage. Floating and pinned windows retain their normal behavior.

If your configuration already runs `hyprpm reload` at startup, it will load HyprShelf along with your other enabled plugins. Otherwise, add this hook.

```lua
hl.on("hyprland.start", function()
    hl.exec_cmd("hyprpm reload")
end)
```

Run `hyprpm update` to refresh managed plugins. Loading or unloading a plugin reloads the configuration. Shelf automatically restores enabled workspaces after a restart or reload.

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

Use `shelf.position("right")` in a binding to change the active shelf in Lua-only mode. Valid edges are `left`, `right`, `top` and `bottom`. The layout reads the edge previously saved by the native menu. Lua-only changes apply until the shelf is toggled off.

## Put a window on stage from a script

Hyprland 0.57.2 supports `hyprctl repl` for calling Lua and reading its result.

```sh
hyprctl repl 'return hl.plugin.hyprshelf.show("0x1234")'
```

Pass the address from `hyprctl clients -j`, with or without the `address:` prefix.
The action returns `true` when it promotes a card and `false` when nothing changes.
It leaves the active window, visible workspaces and pointer in place. In Lua-only mode,
call `package.loaded.hyprshelf.show` instead.

For example, select the GitFourchette window for a profile on workspace 4.

```sh
profile=work
address=$(hyprctl clients -j | jq -er --arg profile "$profile" '
  first(.[] | select(
    .mapped and .class == "org.gitfourchette.gitfourchette" and .workspace.id == 4
    and ((.title | startswith($profile + " · ")) or
         (.title | startswith($profile + " — ")))
    and (.address | test("^0x[0-9a-fA-F]+$"))
  ) | .address)
') && hyprctl repl "return hl.plugin.hyprshelf.show(\"$address\")"
```

## Saved workspaces

Both modes save enabled workspaces in `$XDG_STATE_HOME/hyprshelf/enabled-workspaces`
(default `~/.local/state/hyprshelf/enabled-workspaces`). Shelf restores existing
workspaces at startup and applies saved settings to workspaces created later.
Lua-only writes use `mkdir` and `mktemp`. The enabled list contains workspace keys,
with one hexadecimal-encoded key per line. Strip edges continue to use separate
`.edge` files. Stage and card membership are rebuilt from the windows present.

## Card labels and menu

Right-click a thumbnail or its label. **Show** swaps the card with the stage. **Join stage** adds its windows to the current stage. **Separate windows** turns a grouped card into individual cards. **Close** asks the application to close its window. On a grouped card, choose a window by name and title, or choose **Close entire group**. Applications handle save prompts normally.

Right-click the empty strip for **Strip position**, including when the workspace has no cards. Hover over **Strip position** or a grouped card’s **Close** row to open its submenu beside the main menu. Use Right and Left to enter and leave a submenu with the keyboard, and Enter to choose an action. Escape or a click outside dismisses the menu. Shelf saves the selected edge for each workspace in `$XDG_STATE_HOME/hyprshelf` (by default `~/.local/state/hyprshelf`). Numbered workspaces keep their preference by number and named workspaces by name. A new workspace preference defaults to the left edge.

A single window shows its application icon and name, with its title underneath when different. A small colored tile beside the text follows each window between the strip and stage. Group labels list members in order and show up to three overlapping tiles in their members’ colors. Groups larger than three show the first two members and a count of the remaining windows. Shelf reduces the number of label rows when space is tight.

## Mouse gestures with the plugin

- Drag a card onto the stage to join its group, or along the strip to change its position.
- Drag a stage member onto the strip using Hyprland's window-move binding (commonly **Super+left drag**) or a Wayland title bar that requests a window move.
- Use the compositor's window-resize binding (commonly **Super+right drag**) to move the shared boundary nearest the pressed corner of a grouped pane.

A binding that dispatches `hl.dsp.layout("togglesplit")` (for example Super+J) switches the orientation of the stage group while preserving its proportions and focus.

The drag silhouette follows the pointer. The other windows move aside to show the proposed result. Release over a valid target to apply it.

[Documentation index](README.md)

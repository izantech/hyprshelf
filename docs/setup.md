# Setup and controls

This guide covers the current checkout. For Hyprland `11cbc6c`, [HyprPM](../hyprpm.toml) currently installs HyprShelf **v0.1.0**. See the [v0.1.0 setup guide](https://github.com/izantech/hyprshelf/blob/v0.1.0/docs/setup.md) for the controls in that release. Overview, undo, numbered card shortcuts, strip resizing and automatic collapse are planned for **v0.2.0**.

## Install with HyprPM

HyprShelf targets **Hyprland 0.57.2**, revision `11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947`. Install the HyprPM build dependencies, GCC 15 or newer, make, pkg-config, the development files for Lua 5.5, libeis, GTK 3 and GIO (including gio-unix). HyprPM prepares matching Hyprland headers and may prompt for administrator authentication when installing headers or updating its cache. [HyprPM documentation](https://wiki.hypr.land/Hyprland-Plugins/Using-Plugins/)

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

HyprPM selects the plugin commit pinned for your Hyprland revision when a matching entry exists. Run `hyprpm update` to refresh managed plugins, then log out and back in to load the new HyprShelf binary. The packaged library contains GNU-unique symbols, which can keep the old binary mapped after an unload. Reloading the configuration or unloading and loading the same plugin path can leave the old code running. Shelf restores the active profile once its layout loads.

### Hyprland version mismatch

The plugin loads only on Hyprland revision `11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947` (0.57.2). A distribution build or patched 0.57.2 with a different git hash or plugin ABI hash refuses to load it, and the error appears only in the Hyprland log. Check the revision with `hyprctl version`. If it differs, use the [Lua layout directly](#use-the-lua-layout-directly).

## Build from a checkout

Build from the checkout with the dependencies above and matching Hyprland development headers.

```sh
make -C native
```

To test the compiled plugin, add its absolute path to your test configuration and use the same plugin bindings as above.

```lua
hl.plugin.load("/absolute/path/to/hyprshelf/native/hyprshelf.so")
```

Use only one plugin loader per session. In a separate test configuration, skip the HyprPM startup hook when loading the local library directly.

The development build also supports these bindings.

```lua
hl.bind("CTRL + ALT + Z", function() hl.plugin.hyprshelf.undo() end)
for index = 1, 9 do
    hl.bind("SUPER + ALT + " .. index, function() hl.plugin.hyprshelf.activate(index) end)
end
```

**Super+Alt+1–9** brings the corresponding card to the stage and focuses its last active window. Numbering starts at 1 from the top of a vertical strip or from the left of a horizontal strip. Each group counts as one card. The native plugin shows the numbers on the active monitor while both modifiers are held.

To try [overview](#overview) with **F3** in the demo, add `HYPRSHELF_PREVIEWS=1` to the environment of the [nested launch command](../README.md#try-the-demo).

## Use the Lua layout directly

Load the layout using the absolute path to the checkout. This mode provides the layout and card selection using resized application windows.

```lua
local shelf = require("/absolute/path/to/hyprshelf/hyprshelf.lua")
hl.bind("CTRL + ALT + S", shelf.toggle)
hl.bind("CTRL + mouse:272", shelf.join, { non_consuming = true })
hl.bind("CTRL + ALT + G", shelf.split)
hl.bind("CTRL + ALT + H", shelf.shelve)
hl.bind("CTRL + ALT + Z", shelf.undo)
for index = 1, 9 do
    hl.bind("SUPER + ALT + " .. index, function() shelf.activate(index) end)
end
```

Use `shelf.position("right")` in a binding to change the active shelf in Lua-only mode. Valid edges are `left`, `right`, `top` and `bottom`. The layout reads the edge previously saved by the native menu. Lua-only changes apply until the shelf is toggled off.

Both modes provide `strip_size(pixels)` to set the active workspace’s strip
thickness in logical pixels and `strip_size()` to restore automatic sizing.
Use `collapse_empty(true)` to hide the strip when there are no cards or
`collapse_empty(false)` to reserve its space at all times. Call these functions
on `shelf` in Lua-only mode or on `hl.plugin.hyprshelf` with the native plugin.
Both settings persist per workspace.

## Undo a layout change

Press **Ctrl+Alt+Z** to undo the last successful swap, join, split, shelve, reorder, group resize, or group orientation change on the current Shelf workspace. Undo restores the previous stage, focus, groups, card order, and proportions for the windows still on that workspace. Windows added since the change become individual cards. Each workspace keeps one undo step, which is consumed when used and cleared when Shelf is disabled or the configuration reloads.

Use `hl.plugin.hyprshelf.undo()` or `shelf.undo()` from Lua. The action returns `true` when it restores a layout and `false` when there is no layout to restore.

## Put a window on stage from a script

Hyprland 0.57.2 supports `hyprctl repl` for calling Lua and reading its result.

```sh
hyprctl repl 'return hl.plugin.hyprshelf.show("0x1234")'
```

Pass the address from `hyprctl clients -j`, with or without the `address:` prefix.
The action returns `true` when it promotes a card and `false` when nothing changes.
It leaves the active window, visible workspaces and pointer in place. In Lua-only mode,
call `package.loaded.hyprshelf.show` instead.

For example, select a Kitty window on workspace 4.

```sh
address=$(hyprctl clients -j | jq -er '
  first(.[] | select(
    .mapped and .class == "kitty" and .workspace.id == 4
    and (.address | test("^0x[0-9a-fA-F]+$"))
  ) | .address)
') && hyprctl repl "return hl.plugin.hyprshelf.show(\"$address\")"
```

Use `hl.plugin.hyprshelf.activate(index)` or `package.loaded.hyprshelf.activate(index)`
to select a card by its 1-based position in the active workspace and focus it.
The action returns `false` if the position is invalid or there is no card at that
position.

## Switch Shelf profiles from a script

```sh
hyprctl repl 'return hl.plugin.hyprshelf.profile("work")'
hyprctl repl 'return hl.plugin.hyprshelf.profile()'
```

Pass a name of 1–32 ASCII letters, digits, underscores or hyphens. Names are
case-sensitive. Switching returns `true` on success or if the profile is already
active, and `false` for an invalid name or a storage failure. Calling without
arguments returns the active name. In Lua-only mode, use
`package.loaded.hyprshelf.profile` in the same commands.

Each profile remembers which workspaces have Shelf enabled. Ctrl+Alt+S changes
the current workspace in the active profile. A new profile copies the active
set so you can adjust just the workspaces that differ. The `default` profile
starts with the existing saved set, or an empty set on a fresh install.

Switching preserves focus, visible workspaces and pointer position. A workspace
with Shelf enabled in both profiles keeps its stage and cards. In a layout
script, select the Shelf profile after moving the windows and before calling
`show` to pick the stage window.

Both modes store state in `$XDG_STATE_HOME/hyprshelf` (by default
`~/.local/state/hyprshelf`). `active-profile` contains the active name.
`enabled-workspaces` holds the `default` set, and `enabled-workspaces.<name>`
holds each other profile's set. Each line is one hexadecimal-encoded workspace
key. Shelf restores the last active profile on startup and applies it when
workspaces appear. Strip edges are shared across profiles and stay in separate
`.edge` files. Stage and card membership are rebuilt from the windows present
after a compositor or configuration restart.

## Card labels and menu

Right-click a thumbnail or its label. **Show** swaps the card with the stage. **Join stage** adds its windows to the current stage. **Separate windows** turns a grouped card into individual cards. **Close** asks the application to close its window. On a grouped card, choose a window by name and title, or choose **Close entire group**. Applications handle save prompts normally.

Right-click the empty strip for **Strip position**, including when the workspace has no cards. Hover over **Strip position** or a grouped card’s **Close** row to open its submenu beside the main menu. Use Right and Left to enter and leave a submenu with the keyboard, and Enter to choose an action. Escape or a click outside dismisses the menu. Shelf saves the selected edge for each workspace in `$XDG_STATE_HOME/hyprshelf` (by default `~/.local/state/hyprshelf`). Numbered workspaces keep their preference by number and named workspaces by name. A new workspace preference defaults to the left edge.

Drag the boundary between the strip and the stage with the left mouse button to
resize the strip. Automatic sizing starts at one fifth of the available width or
height, up to 240 logical pixels. Custom sizes range from 64 logical pixels to
45% of the available dimension on typical monitors.

The strip reserves space even when it contains no cards. Choose **Hide when
empty** under **Strip position** to give that space back to the stage until a
card appears. Right-click the workspace edge where the collapsed strip was to
choose **Always show strip**. Drag a member of a stage group toward that edge to
shelve it and bring the strip back.

A single window shows its application icon and name, with its title underneath when different. A small colored tile beside the text follows each window between the strip and stage. Group labels list members in order and show up to three overlapping tiles in their members’ colors. Groups larger than three show the first two members and a count of the remaining windows. Shelf reduces the number of label rows when space is tight.

## Overview

Overview is planned for **v0.2.0**. To use it now, [build the native plugin from this checkout](#build-from-a-checkout). The Lua-only layout and the current HyprPM release lack the overview action.

Bind the toggle to a key of your choice. If you already use **F3** for Hyprexpo, replace that binding. HyprShelf draws its own overview and has no Hyprexpo dependency.

```lua
hl.bind("F3", function() hl.plugin.hyprshelf.overview() end)
```

Open overview on the focused monitor. The bar lists that monitor’s workspaces. The grid shows windows on the current workspace, including parked Shelf windows and floating windows. Pinned windows appear on every space on the monitor and count toward each total. Overview also works when Shelf is off or a window is fullscreen.

### Controls

Overview uses Hyprland's active keyboard, mouse button and wheel bindings automatically. You can change them in Hyprland without updating Shelf. For example, if you bind a side button to the next workspace, it switches workspaces while overview stays open.

Overview reserves unmodified left clicks and drags, **Escape**, **0–9**, **P** and **Ctrl+Shift+Left/Right**. Modified shortcuts such as **Super+2** still follow your Hyprland configuration. During a left-button gesture, overview ignores other mouse buttons and scrolling. Unbound input stays out of the windows behind overview.

| Action | Control |
| --- | --- |
| Focus a window and leave overview | Click its preview. A parked window brings its Shelf group on stage. |
| Switch workspace and keep overview open | Click a space or press **1–9** for its position in the bar. |
| Move a window | Drag it to a space, **New Space** or **Aux**. |
| Create a workspace | Click **New Space**. The button appears when the bar has fewer than nine regular spaces. |
| Remove a space | Click its **×**. Windows move left, or right for the first space. The last space stays. |
| Reorder the bar | Drag a space horizontally or press **Ctrl+Shift+Left/Right** for the active space. |
| Toggle the special workspace | Click **Aux** or press **0**. |
| Toggle Shelf on the visible workspace | Click **Shelf**. |
| Pin or unpin a floating window | Hover and press **P** or click the diamond. Exit fullscreen first. Unpin before moving. |
| Request that an application close | Press and release on the **×** in its header. Move off the button before releasing to cancel. |
| Leave overview | Click the background, use your overview shortcut or press **Escape**. During a drag, **Escape** cancels the drag first. |

### Workspace numbers and empty spaces

Each monitor starts at **Space 1**. For example, if the second monitor has Hyprland workspaces 6 and 7, overview labels them **Space 1** and **Space 2**. Named workspaces show their local position alongside the name. The numbers follow the bar order as you move or remove spaces and match the digit shortcuts in overview.

For that second monitor, **2** selects workspace 7. A **Super+2** binding to Hyprland workspace 2 still selects workspace 2. Reordering changes only the bar. Hyprland IDs, workspace names and rules stay the same. You can click existing spaces beyond the ninth.

**New Space** picks the lowest available positive Hyprland ID, skipping IDs reserved by other slots or bound to another monitor. Clicking it switches to the new workspace. Dropping a window on it moves the window there and keeps the current space selected.

Hyprland can discard an empty workspace when you leave it. Overview keeps its place in the bar and recreates the workspace when you select it or move a window there. Removing a space frees its slot. A workspace that becomes active again can reappear. Empty slots and custom ordering are held in memory and disappear when you restart the session.

### Aux

Aux uses the visible special workspace if one is open. Otherwise it uses `special:hyprshelf` and adds a monitor suffix if another monitor owns that space. Select a regular space to hide Aux.

[How overview works](overview.md) · [Documentation index](README.md)

## Mouse gestures with the plugin

- Drag a card onto the stage to join its group, or along the strip to change its position.
- Drag a stage member onto the strip using Hyprland's window-move binding (commonly **Super+left drag**) or a Wayland title bar that requests a window move.
- Use the compositor's window-resize binding (commonly **Super+right drag**) to move the shared boundary nearest the pressed corner of a grouped pane.

A binding that dispatches `hl.dsp.layout("togglesplit")` (for example Super+J) switches the orientation of the stage group while preserving its proportions and focus.

The drag silhouette follows the pointer. The other windows move aside to show the proposed result. Release over a valid target to apply it.

Drop a window on another monitor to move it to the workspace visible there. If Shelf is enabled there, the window takes the stage. Only the dragged window moves, even when it belongs to a group.

[Documentation index](README.md)

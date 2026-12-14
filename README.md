# HyprShelf

> [!WARNING]
> This project was vibecoded. Use at your own risk.

![HyprShelf promoting cards, joining a group and dragging a card along the strip](docs/media/hyprshelf.gif)

HyprShelf is based on [Omarchy Stage](https://github.com/olivoil/omarchy-stage). It gives a Hyprland workspace a stage for the windows you are using and a shelf of smaller cards along one edge. Click a card to bring its windows on stage together. The windows you were using take its place, so the other cards stay where you left them.

Turn Shelf on independently in each workspace. By default, the strip stays reserved while Shelf is on, even with a single window. Toggle it off to return to the previous layout. Hyprland rebuilds that layout's tile tree.

## Versions and compatibility

| HyprShelf | Hyprland | Availability |
| --- | --- | --- |
| v0.1.0 | 0.57.2 (`11cbc6c`) | Current HyprPM release |
| v0.2.0 (in development) | 0.57.2 (`11cbc6c`) | [Build from this checkout](docs/setup.md#build-from-a-checkout) |

## Install with HyprPM

```sh
hyprpm update
hyprpm add https://github.com/izantech/hyprshelf
hyprpm enable hyprshelf
hyprpm reload
```

Bind the workspace toggle in your Hyprland Lua configuration.

```lua
hl.bind("CTRL + ALT + S", function() hl.plugin.hyprshelf.toggle() end)
```

Right-click a card or the empty strip to choose an edge for that workspace. The menu also lets you show, join, separate or close card windows. Labels identify each application and distinguish windows in a group.

See [setup and controls](docs/setup.md) for build dependencies, startup and the other bindings.

## Coming in v0.2.0

This checkout adds [undo](docs/setup.md#undo-a-layout-change), numbered card shortcuts, a resizable strip that can collapse when empty, and a native workspace overview. HyprPM still installs v0.1.0 for the supported Hyprland revision.

### Workspace overview

The native plugin can show the focused monitor’s workspaces above a live grid of windows. Click a preview to focus it, drag it to another workspace or drop it on **New Space**. Your Hyprland workspace shortcuts keep working while the grid is open.

![Overview with two workspaces, two window previews, Shelf, New Space and Aux](docs/media/overview.png)

To try overview before release, [build the native plugin](docs/setup.md#build-from-a-checkout) and choose a shortcut in your Hyprland Lua configuration, for example **F3**.

```lua
hl.bind("F3", function() hl.plugin.hyprshelf.overview() end)
```

[Overview controls and workspace numbering](docs/setup.md#overview)

## Try the demo

From the repository root in an existing Wayland session, start the nested demo with Hyprland 0.57.2, Kitty and Bash.

```sh
LIBSEAT_BACKEND=seatd SEATD_SOCK=/dev/null \
    HYPRLAND_NO_SD_VARS=1 HYPRLAND_NO_SD_NOTIFY=1 \
    Hyprland --config "$PWD/examples/hyprland.lua"
```

Three terminals open. Focus A and press **Ctrl+Alt+S**. Click B, then C. Each click swaps the selected terminal with the one on stage. Press **Ctrl+Alt+Escape** to exit the demo.

| In the example | Action |
| --- | --- |
| F3 | Toggle overview in the [native demo](docs/setup.md#build-from-a-checkout) |
| Ctrl+Alt+S | Toggle Shelf on the current workspace |
| Click a card | Bring its group on stage and focus the selected window |
| Ctrl+click a card | Join its group to the windows already on stage |
| Super+J or F9 | Toggle the stage group between horizontal and vertical |
| Ctrl+Alt+G over a grouped card | Split the group into separate cards |
| Ctrl+Alt+H | Move the focused stage window to the shelf |
| Ctrl+Alt+Z | Undo the last layout change on the current workspace |
| Super+Alt+1–9 | Show and focus a card by its position |
| Ctrl+Alt+Return | Open another terminal |

The demo runs the Lua layout by default and resizes applications to fit their cards. The HyprPM plugin keeps Wayland previews live at their stage viewport size, consumes the selection click and adds drag gestures. Use it to drag cards onto the stage, rearrange the shelf, or move a stage window back to the strip.

[Set up Shelf in your own session](docs/setup.md) · [Documentation index](docs/README.md) · [Third-party notices](THIRD_PARTY_NOTICES.md)

## License

HyprShelf's original code is available under the [MIT License](LICENSE). Adapted components retain their [third-party notices](THIRD_PARTY_NOTICES.md).

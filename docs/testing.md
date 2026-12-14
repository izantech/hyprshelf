# Testing and compatibility

Run commands from the repository root. The pure Lua model suite exercises state transitions and geometry without a running compositor.

```sh
lua tests/model.lua
sh tests/preferences.sh
```

The integration fixtures start a nested Hyprland with private XDG directories and send input to that instance. They require a parent Wayland socket, Python, Kitty, wlrctl and wtype. Visual checks also use grim and Pillow. The browser fixture needs a Wayland Chromium-based browser. Use a headless parent with a private Wayland socket when the desktop is in use. A parent socket from the interactive session opens a visible test window. Use a fixture's `--help` for executable overrides.

```sh
parent="/absolute/path/to/private/runtime/wayland-1"
plugin="$PWD/native/hyprshelf.so"
python tests/swaps.py "$parent"
make -C native
python tests/groups.py "$parent" --plugin "$plugin" --packaged
python tests/preview.py "$parent" --plugin "$plugin" --packaged --scale 1.6
```

`--packaged` starts the nested compositor with the Lua code embedded in the plugin and uses the public `hl.plugin.hyprshelf` actions.

| Fixture in [tests](../tests/) | What it checks |
| --- | --- |
| `workspace_state.py` | Profile switching, isolated toggles, late workspace creation, persistence across restarts and reloads, and hidden-workspace promotion without focus or pointer changes. Run in Lua-only and packaged modes at scales 1 and 1.6. |
| `swaps.py` | A → B → C swaps, stable slots, numbered shortcuts, focus and layout restoration |
| `groups.py` | Join, split, restore, undo, close and move. The optional plugin adds drag and resize coverage. |
| `menu.py` | Four strip positions, live strip resizing, empty-strip collapse, label and card input, keyboard navigation, close actions, stale targets and persisted workspace preferences across a compositor restart. Use `--frames DIRECTORY --save-dialog` for captures and the GTK confirmation client. |
| `desktop.py` | Per-workspace layout rules, fullscreen, floating and pinned windows, monitor migration and disconnect. Use `--plugin` to test dragging between monitors with Shelf and dwindle. Supply `--overview` with a matching hyprexpo plugin to exercise F3. |
| `preview.py` | Responsive browser viewport, motion and selection clicks. Compare `--lua-control` with `--plugin` at scales 1 and 1.6. |
| `subsurface.py` | Subsurface placement, cropping, damage and transient activation. Builds its client with a C compiler, wayland-scanner, wayland-protocols and Wayland client headers. |
| `drag.py`, `drag_bounds.py`, `drag_animation.py` | Drop outcomes, aspect ratio, decorated bounds and animation. Bounds options cover workspace overrides, portrait groups and offset monitors. |
| `xdg_move.py` | Client-initiated Wayland title-bar moves and release handling |
| `capture.py` | Regenerates the README media in `docs/media/` with the packaged plugin |

## After a Hyprland upgrade

The plugin checks the Hyprland revision and plugin ABI hash at load time. Inspect each private hook's signature and call sites in the matching compositor source before updating the pin. The current implementation intercepts Wayland backend configuration, surface rendering and damage, pointer routing, keyboard modifier updates and layout drag initiation.

Run the Lua-only swap test first. Build against the reviewed headers, load and unload the plugin in a nested compositor, then repeat the browser, group, input and desktop checks. Compare drag hit targets and rendered boundaries at both integer and fractional scale.

[Native setup and pinned revision](setup.md#install-with-hyprpm) · [Documentation index](README.md)

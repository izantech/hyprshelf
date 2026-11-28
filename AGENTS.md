# Working on HyprShelf

Start with the [documentation index](docs/README.md). The [README](README.md) is the user entry point for trying Shelf.

| Change | Start here | Verify with |
| --- | --- | --- |
| Membership, slot order, normalized frames, drop decisions | [Model](shelf/model.lua) | `lua tests/model.lua`, then the group fixture |
| Workspace rules, relayout, focus, tags, Lua bindings | [Layout adapter](hyprshelf.lua) | Three-window and desktop fixtures |
| Client sizing, damage, input, drag overlays | [Native plugin](native/main.cpp) | Build the plugin and run the affected nested fixtures at scales 1 and 1.6 |
| HyprPM install and plugin entry points | [Manifest](hyprpm.toml) and [native plugin](native/main.cpp) | Build from a clean checkout and test plugin bindings in a nested session |

Keep the model independent of Hyprland. Use stable window IDs for membership and native addresses at the plugin boundary. A projected drop and its committed drop should use the same model transition. Keep the Lua-only path functional.

Run compositor tests in a nested session. Loading or unloading a plugin reloads the compositor configuration and clears session-local Shelf state. Restart the compositor to verify a replacement plugin binary. Review private hook signatures and call sites against the exact pinned compositor source when changing native compatibility. See [testing and upgrade checks](docs/testing.md).

Keep end-user setup in the README or setup guide and implementation details in the relevant indexed page. Keep attribution for adapted code in [third-party notices](THIRD_PARTY_NOTICES.md).

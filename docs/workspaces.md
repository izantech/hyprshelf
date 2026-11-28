# Workspace lifecycle

The [Lua adapter](../hyprshelf.lua) registers a tiled layout with Hyprland. On activation, `Shelf.toggle` enables a layout rule for the current workspace. Each enabled workspace has its own state. Switching focus between workspaces leaves their groups and card order intact.

## Relayout and focus

On recalculation the adapter reads the layout targets and their usable area. It collects mapped tiled windows with stable IDs, excludes floating and pinned windows, and reconciles the model against that list. All members remain on the original workspace. The layout places the stage and cards there directly, so workspace navigation and overview tools can still find them.

Card windows carry the `hyprshelf-card` tag. Its window rule suppresses follow-mouse focus on hover. A deliberate focus change, such as selection from a window picker, can promote a card. The handler rechecks the workspace and active window before applying a deferred promotion. With native previews, focusing a floating transient can also promote its tiled parent when Hyprland exposes the parent relationship.

An external `show(address)` call resolves the window's workspace and promotes its
card through the model without focusing it. Native mode recalculates that space
directly. Lua-only mode places its windows using the workspace's last layout context.

## Leaving and restoring the layout

Closing or moving a window removes it from its old set. Monitor migration recalculates positions from the workspace's new usable area. Fullscreen uses the compositor's fullscreen placement, and Shelf resumes when fullscreen ends.

Disabling Shelf removes card tags, clears native window roles and disables the workspace layout rule. The underlying layout becomes effective again. A removed workspace or configuration unload also releases the session state. Groups last for the current configuration session. The enabled set is written
atomically on explicit toggles. Keys use the workspace number, `name:<name>` or
`special:<name>`. Keeping the monitor out of the key preserves the setting across
monitor migration. Restoration enables saved workspaces explicitly on startup,
config reload and workspace creation.

[State and geometry](layout.md) · [Documentation index](README.md)

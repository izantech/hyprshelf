# Native overview

See [setup and controls](setup.md#overview) for the Lua binding, workspace numbers and gestures. Overview runs inside the native plugin. It can show a workspace using any layout.

## Opening and closing

The `overview` Lua action in [main.cpp](../native/main.cpp) toggles the overlay on the focused monitor. Opening requires an unlocked session and available input. An active layout drag, strip resize, seat grab or layer with exclusive keyboard focus can prevent it from opening.

[overview.cpp](../native/overview.cpp) holds the output, current press and most recent tile geometry. Opening clears pointer focus and requests software cursor rendering. Dismissal releases the keyboard handler and cursor overrides. A configuration reload, session lock, monitor removal, monitor layout change or plugin unload dismisses the overlay. Switching workspaces refreshes the grid.

## Workspace identity

[overview_host.cpp](../native/overview_host.cpp) keeps a bar per monitor. Each slot has a stable internal ID, a Hyprland selector, a display name and a weak workspace reference. The bar initially sorts numbered workspaces by ID, followed by named workspaces. New arrivals append to the bar.

A drag tracks the slot ID. Reordering rotates slots, and each digit selects the slot at that position. The selector lets the plugin recreate an empty workspace after Hyprland releases it. If the workspace moves to another monitor, synchronization removes the old slot. Removing a space moves its windows to a neighbor and suppresses the empty source until it disappears, becomes visible or gains windows.

Each snapshot collects mapped windows that Hyprland has not marked hidden on the selected monitor and sorts grid entries by stable window ID. It includes pinned windows alongside the current workspace’s windows. The snapshot resolves a clicked tile’s native address before dispatching a window action. Focusing a parked window follows the usual [Shelf focus path](workspaces.md#relayout-and-focus).

## Rendering and input

[overview_render.cpp](../native/overview_render.cpp) lays out the bar and grid in logical monitor coordinates. Drawing and hit testing share the [frame geometry](../native/overview.hpp). Each preview fits the current surface tree into a tile, applies viewport cropping and clips subsurfaces to the preview. Surface damage refreshes the corresponding cell. Moving a dragged preview invalidates the monitor.

The plugin draws at `RENDER_LAST_MOMENT` so status bars cannot cover the workspace controls. Hyprland has already queued the software cursor at this stage, so the plugin draws it again above the overlay.

The keyboard listener handles reserved controls before Hyprland resolves bindings. A seat handler consumes unclaimed keys afterwards. The plugin routes other mouse buttons and wheel events to Hyprland’s binding manager using the seat’s active pointer. It tracks button presses through release, even if a binding dismisses overview. A plain left press starts an overview gesture and blocks other pointer actions until release or cancellation.

[Testing and compatibility](testing.md#overview-checks) · [Documentation index](README.md)

# Live previews and input

The Lua layout places real windows in the shelf. With Lua alone, applications receive the smaller card size. A responsive page can switch to a narrow layout and the initial selection click can reach the application.

## From client surface to card

For an eligible Wayland card, the adapter gives the [native plugin](../native/main.cpp) the logical content dimensions the window would have on stage. The plugin's configure hook reports those dimensions to the client. Rendering scales the current surface tree into the card, accounting for subsurface offsets, viewport cropping and monitor scale. Client damage invalidates the displayed preview, so a parked animation continues to update. XWayland cards use ordinary resized windows.

The adapter asks the plugin for the effective content box of a proposed placement. This accounts for compositor spacing, workspace overrides and window decoration extents. The overlay also reads each window's rounding, rounding power and border. It converts logical geometry to monitor pixels when drawing.

## From pointer press to drop

The plugin intercepts card selection to consume the promotion click. Hover shows the grab cursor. A drag can also begin through a compositor move binding or a client's Wayland title-bar move request. Resize gestures travel through a separate path, so ending a resize over the strip still performs a resize.

Lua computes the proposed layout from the current pointer position and passes projected boxes to the plugin. The native renderer draws the silhouette, vacancy and destination outline and animates the affected windows using Hyprland's window-movement settings. Client sizes and set membership are committed on release. Returning to the original slot clears the proposed change.

[Workspace lifecycle](workspaces.md) · [Documentation index](README.md)

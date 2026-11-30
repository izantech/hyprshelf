# State and geometry

The [Lua model](../shelf/model.lua) holds one stage set and an ordered list of card sets per enabled workspace. Each set contains ordered window IDs, a focused member and, for grouped layouts, normalized rectangles keyed by member ID. Two windows from the same application can belong to different sets.

| Operation | Model transition |
| --- | --- |
| Enable | Put the focused eligible window on stage, or use the first eligible target. Create a singleton card for each remaining window. |
| Promote | Swap the whole selected set with the stage in the selected slot. Focus the selected member. |
| Join | Remove the incoming card and combine its members with the stage. Divide space in proportion to the two member counts, side by side in landscape and stacked in portrait. Preserve each set's internal arrangement. |
| Split or reorder | Replace a grouped card in place with its individual members in order, or move an entire card to the chosen slot. |
| Shelve | Take one member out of a grouped stage and insert a singleton card. If the stage has one member, swap with the first card when available. |
| Reconcile | Remove departed members and empty sets. A new window takes the stage and the old stage becomes the first card. If the stage becomes empty, promote the first surviving card. |

## Placement

`model.geometry` takes a usable rectangle in logical coordinates. By default the strip occupies one fifth of the dimension perpendicular to its edge, capped at 240 logical pixels. The default reserves that space even with zero cards. Slots run top to bottom along vertical edges and left to right along horizontal edges. The model centers the slots and shrinks them to fit. Each slot contains a thumbnail and a label immediately below it. All slots share the same label height. Lua-only mode uses the whole slot for the thumbnail.

Strip thickness and empty-strip visibility are workspace preferences. The model
applies the same thickness limits to live and projected geometry. A collapsed
strip gives the stage the entire work area. A stage group can still shelve a
member by dragging it over the strip’s usual region.

`model.placements` maps each normalized member rectangle into a stage pane or a card slot. Moving a shared boundary updates those normalized frames, so shelving and restoring a resized group preserves its proportions. The native renderer fits grouped previews to their stage aspect ratio.

During a drag, `drop_target` identifies the proposed action. `project_drop` applies it to a temporary state to calculate the destination and vacated space. On release, `drop` resolves the pointer position and applies the transition to the real workspace state.

[Live previews and input](previews.md) · [Documentation index](README.md)

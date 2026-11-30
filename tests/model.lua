local model = require("shelf.model")

local function expect_roles(state, stage, ...)
    assert((state.stage and state.stage.focus) == stage, "unexpected stage window")
    assert(not state.stage or #state.stage.members == 1)
    assert(#state.cards == select("#", ...), "unexpected card count")
    for index, card in ipairs(state.cards) do
        assert(#card.members == 1 and card.members[1] == select(index, ...), "unexpected card at slot " .. index)
    end
end

local state = model.new()
model.reconcile(state, { "B", "A", "C" }, "A")
expect_roles(state, "A", "B", "C")
assert(model.promote(state, "B"))
expect_roles(state, "B", "A", "C")
assert(model.promote(state, "C"))
expect_roles(state, "C", "A", "B")
assert(not model.promote(state, "C"), "stage focus changed roles")
assert(not model.promote(state, "missing"), "unknown window changed roles")
model.reconcile(state, { "C", "B", "A" }, "B")
expect_roles(state, "C", "A", "B")

model.reconcile(state, { "A", "B", "C", "D" }, "D")
expect_roles(state, "D", "C", "A", "B")
model.reconcile(state, { "A", "B", "C" })
expect_roles(state, "C", "A", "B")
model.reconcile(state, { "B", "C" })
expect_roles(state, "C", "B")
model.reconcile(state, { "B", "E" })
expect_roles(state, "E", "B")
model.reconcile(state, { "B" })
expect_roles(state, "B")
model.reconcile(state, {})
expect_roles(state, nil)
model.reconcile(state, { "F", "G", "F" }, "missing")
expect_roles(state, "F", "G")

local other_workspace = model.new()
model.reconcile(other_workspace, { "H", "I" }, "I")
expect_roles(other_workspace, "I", "H")
expect_roles(state, "F", "G")

local function expect_members(set, focus, ...)
    assert(set.focus == focus, "unexpected focused member")
    assert(#set.members == select("#", ...), "unexpected set size")
    for index, member in ipairs(set.members) do
        assert(member == select(index, ...), "unexpected member at position " .. index)
    end
end

local function expect_rect(rect, x, y, w, h)
    assert(math.abs(rect.x - x) < 1e-8 and math.abs(rect.y - y) < 1e-8
        and math.abs(rect.w - w) < 1e-8 and math.abs(rect.h - h) < 1e-8, "unexpected member rectangle")
end

local group = model.new()
local group_area = { x = -1000, y = 50, w = 1000, h = 600 }
model.reconcile(group, { "A", "B", "C", "D" }, "A")
assert(model.join(group, "B", group_area))
expect_members(group.stage, "B", "A", "B")
assert(model.toggle_split(group))
expect_rect(model.placements(group.stage, group_area).B, -1000, 350, 1000, 300)
assert(model.toggle_split(group))
assert(not model.toggle_split(model.new()))
assert(not model.is_card(group, "B") and model.is_stage(group, "B"))
local positions = model.placements(group.stage, group_area)
expect_rect(positions.A, -1000, 50, 500, 600)
expect_rect(positions.B, -500, 50, 500, 600)
assert(model.resize_stage(group, "A", group_area, 150, 0, 1, 0))
assert(model.promote(group, "D"))
expect_members(group.cards[1], "C", "C")
expect_members(group.cards[2], "B", "A", "B")
local card_area = { x = -180, y = 150, w = 160, h = 100 }
local preview = model.placements(group.cards[2], card_area)
expect_rect(preview.A, -180, 150, 104, 100)
expect_rect(preview.B, -76, 150, 56, 100)

assert(model.promote(group, "A"))
expect_members(group.stage, "A", "A", "B")
local resized_area = { x = 440, y = 100, w = 1600, h = 800 }
local restored = model.placements(group.stage, resized_area)
expect_rect(restored.A, 440, 100, 1040, 800)
expect_rect(restored.B, 1480, 100, 560, 800)
assert(model.focus_stage(group, "B"))
assert(not model.focus_stage(group, "D"))
model.reconcile(group, { "A", "B", "C", "D", "E" }, "E")
expect_members(group.stage, "E", "E")
expect_members(group.cards[1], "B", "A", "B")
model.reconcile(group, { "A", "B", "C", "D" })
expect_members(group.stage, "B", "A", "B")

assert(model.promote(group, "C"))
assert(model.reorder(group, "B", 2))
expect_members(group.cards[1], "D", "D")
expect_members(group.cards[2], "B", "A", "B")
assert(model.split(group, "B"))
expect_roles(group, "C", "D", "A", "B")
assert(not model.split(group, "A"))
assert(not model.reorder(group, "B", 3))
assert(model.shelve(group, "C"))
expect_roles(group, "D", "C", "A", "B")
assert(model.join(group, "A", { x = 0, y = 0, w = 400, h = 800 }))
positions = model.placements(group.stage, { x = 0, y = 0, w = 400, h = 800 })
expect_rect(positions.D, 0, 0, 400, 400)
expect_rect(positions.A, 0, 400, 400, 400)
assert(model.shelve(group, "A", 2))
expect_roles(group, "D", "C", "A", "B")

assert(model.join(group, "A", group_area))
assert(model.join(group, "B", group_area))
expect_members(group.stage, "B", "D", "A", "B")
model.reconcile(group, { "A", "C", "D" })
expect_members(group.stage, "D", "D", "A")
assert(not model.is_stage(group, "B") and not model.is_card(group, "B"))
assert(model.promote(group, "C"))
assert(model.join(group, "D", group_area))
expect_members(group.stage, "D", "C", "D", "A")
positions = model.placements(group.stage, group_area)
expect_rect(positions.C, -1000, 50, 1000 / 3, 600)
expect_rect(positions.D, -1000 + 1000 / 3, 50, 1000 / 3, 600)
expect_rect(positions.A, -1000 + 2000 / 3, 50, 1000 / 3, 600)
model.reconcile(group, { "C" })
expect_roles(group, "C")
assert(not model.shelve(group, "C"))

local drag = model.new()
local work = { x = 100, y = 60, w = 1000, h = 800 }
model.reconcile(drag, { "A", "B", "C" }, "A")
local stage_area, slots = model.geometry(work, #drag.cards)
assert(not model.drop(drag, "B", 99, 100, work, stage_area, slots))
assert(model.drop(drag, "B", 150, slots[2].y + slots[2].h / 2, work, stage_area, slots))
expect_roles(drag, "A", "C", "B")
assert(model.drop(drag, "B", 500, 100, work, stage_area, slots))
expect_members(drag.stage, "B", "A", "B")
stage_area, slots = model.geometry(work, #drag.cards)
assert(model.drop(drag, "C", 500, 100, work, stage_area, slots))
expect_members(drag.stage, "C", "A", "B", "C")
stage_area, slots = model.geometry(work, #drag.cards)
assert(model.drop(drag, "C", 150, 100, work, stage_area, slots))
expect_members(drag.stage, "A", "A", "B")
expect_members(drag.cards[1], "C", "C")
assert(not model.drop(drag, "A", 500, 100, work, stage_area, slots))

local reorder_preview = model.new()
model.reconcile(reorder_preview, { "A", "B", "C" }, "A")
local reorder_stage, reorder_slots = model.geometry(work, 2)
local reorder_plan = model.drop_target(reorder_preview, "C", 150, reorder_slots[1].y, work, reorder_stage, reorder_slots)
local reordered, _, _, reorder_target, reorder_source =
    model.project_drop(reorder_preview, "C", work, reorder_stage, reorder_slots, reorder_plan)
expect_roles(reordered, "A", "C", "B")
expect_roles(reorder_preview, "A", "B", "C")
assert(reorder_target.y == reorder_slots[1].y and reorder_source.y == reorder_slots[2].y)

local preview_state = model.new()
local preview_area = { x = -100, y = 60, w = 800, h = 700 }
model.reconcile(preview_state, { "A", "B" }, "A")
stage_area, slots = model.geometry(preview_area, 1)
assert(stage_area.h > stage_area.w)
local plan = model.drop_target(preview_state, "B", 350, 300, preview_area, stage_area, slots)
assert(plan.action == "join")
local projected, projected_stage, projected_slots, target, vacancy =
    model.project_drop(preview_state, "B", preview_area, stage_area, slots, plan)
expect_roles(preview_state, "A", "B")
expect_members(projected.stage, "B", "A", "B")
assert(#projected_slots == 0)
expect_rect(target, 60, 410, 640, 350)
expect_rect(vacancy, slots[1].x, slots[1].y, slots[1].w, slots[1].h)
local previewed = model.placements(projected.stage, projected_stage)
expect_rect(previewed.A, 60, 60, 640, 350)
assert(model.drop(preview_state, "B", 350, 300, preview_area, stage_area, slots))
positions = model.placements(preview_state.stage, projected_stage)
expect_rect(positions.B, target.x, target.y, target.w, target.h)
expect_rect(positions.A, previewed.A.x, previewed.A.y, previewed.A.w, previewed.A.h)

stage_area, slots = model.geometry(preview_area, 0)
expect_rect(stage_area, 60, 60, 640, 700)
assert(not model.drop_target(preview_state, "A", stage_area.x, 300, preview_area, stage_area, slots))
plan = model.drop_target(preview_state, "A", -95, 300, preview_area, stage_area, slots)
assert(plan.action == "shelve")
projected, projected_stage, projected_slots, target, vacancy =
    model.project_drop(preview_state, "A", preview_area, stage_area, slots, plan)
expect_roles(projected, "B", "A")
expect_rect(target, -100, 350, 160, 120)
expect_rect(vacancy, 60, 60, 640, 350)
expect_rect(model.placements(projected.stage, projected_stage).B, 60, 60, 640, 700)
expect_members(preview_state.stage, "B", "A", "B")
positions = model.placements(preview_state.stage, stage_area)
expect_rect(positions.B, 60, 410, 640, 350)
assert(model.drop(preview_state, "A", -95, 300, preview_area, stage_area, slots))
expect_roles(preview_state, "B", "A")
expect_rect(model.placements(preview_state.stage, projected_stage).B, 60, 60, 640, 700)

local resize = model.new()
local tiled = { x = 100, y = 60, w = 800, h = 600 }
local portrait = { x = 100, y = 60, w = 300, h = 600 }
model.reconcile(resize, { "A", "B", "C", "D" }, "B")
assert(model.join(resize, "C", portrait))
assert(model.promote(resize, "A"))
assert(model.join(resize, "B", tiled))
assert(model.resize_stage(resize, "A", tiled, 400 - 800 / 3, 0, 1, 0))
assert(model.resize_stage(resize, "B", tiled, 0, -60, 0, 1))
assert(not model.resize_stage(resize, "A", tiled, 50, 10, -1, -1))
assert(model.resize_stage(resize, "B", tiled, 100, 60, -1, 1))
positions = model.placements(resize.stage, tiled)
expect_rect(positions.A, 100, 60, 500, 600)
expect_rect(positions.B, 600, 60, 300, 300)
expect_rect(positions.C, 600, 360, 300, 300)
assert(model.resize_stage(resize, "A", tiled, -10000, 0, 1, 0))
positions = model.placements(resize.stage, tiled)
expect_rect(positions.A, 100, 60, 32, 600)
expect_rect(positions.B, 132, 60, 768, 300)
expect_rect(positions.C, 132, 360, 768, 300)
assert(not model.resize_stage(resize, "A", tiled, -200, 0, 1, 0))
assert(not model.resize_stage(resize, "D", tiled, 200, 0, 1, 0))
assert(model.promote(resize, "D"))
assert(model.promote(resize, "C"))
positions = model.placements(resize.stage, tiled)
expect_rect(positions.C, 132, 360, 768, 300)

local quadrants = model.new()
model.reconcile(quadrants, { "A", "B", "C", "D" }, "A")
assert(model.join(quadrants, "C", portrait))
assert(model.promote(quadrants, "B"))
assert(model.join(quadrants, "D", portrait))
assert(model.promote(quadrants, "A"))
assert(model.join(quadrants, "B", tiled))
assert(model.resize_stage(quadrants, "A", tiled, 100, 0, 1, 0))
positions = model.placements(quadrants.stage, tiled)
expect_rect(positions.A, 100, 60, 500, 300)
expect_rect(positions.B, 600, 60, 300, 300)
expect_rect(positions.C, 100, 360, 400, 300)
expect_rect(positions.D, 500, 360, 400, 300)

local area = { x = -1920, y = 42, w = 1920, h = 1140 }
local stage, cards = model.geometry(area, 0)
expect_rect(stage, -1680, 42, 1680, 1140)
assert(#cards == 0)

stage, cards = model.geometry(area, 2)
assert(#cards == 2)
expect_rect(stage, -1680, 42, 1680, 1140)
assert(stage.x > area.x and stage.x + stage.w == area.x + area.w)
assert(stage.y == area.y and stage.h == area.h)
assert(cards[1].x == area.x and cards[1].x + cards[1].w == stage.x)
assert(cards[1].y - area.y == area.y + area.h - (cards[2].y + cards[2].h))
assert(cards[1].y + cards[1].h == cards[2].y)

area = { x = 1920.5, y = 63.25, w = 800, h = 600 }
stage, cards = model.geometry(area, 16)
assert(#cards == 16)
assert(stage.x == 2080.5 and stage.w == 640)
for index, card in ipairs(cards) do
    assert(card.x == area.x and card.w > 0 and card.h > 0)
    assert(card.x + card.w == stage.x)
    assert(card.y >= area.y and card.y + card.h <= area.y + area.h)
    if index > 1 then
        assert(card.y == cards[index - 1].y + cards[index - 1].h)
    end
end

local edges = {
    { name = "left", stage = { 60, 60, 640, 600 }, strip = { -100, 60, 160, 600 }, drop = { -99, 61 } },
    { name = "right", stage = { -100, 60, 640, 600 }, strip = { 540, 60, 160, 600 }, drop = { 699, 61 } },
    { name = "top", stage = { -100, 180, 800, 480 }, strip = { -100, 60, 800, 120 }, drop = { -99, 61 } },
    { name = "bottom", stage = { -100, 60, 800, 480 }, strip = { -100, 540, 800, 120 }, drop = { -99, 659 } },
}
local edge_area = { x = -100, y = 60, w = 800, h = 600 }
for _, edge in ipairs(edges) do
    local horizontal = edge.name == "top" or edge.name == "bottom"
    local edge_state = model.new()
    model.reconcile(edge_state, { "A", "B", "C" }, "A")
    assert(model.label_rows(edge_state) == 2)
    local edge_stage, edge_slots, strip = model.geometry(edge_area, 2, edge.name, 2)
    expect_rect(edge_stage, table.unpack(edge.stage))
    expect_rect(strip, table.unpack(edge.strip))
    for _, slot in ipairs(edge_slots) do
        assert(slot.label.rows == 2 and slot.label.h > 0 and slot.thumbnail.h > 0)
        expect_rect(slot.thumbnail, slot.x, slot.y, slot.w, slot.h - slot.label.h)
        expect_rect(slot.label, slot.x, slot.y + slot.thumbnail.h, slot.w, slot.label.h)
        assert(slot.x >= strip.x and slot.x + slot.w <= strip.x + strip.w)
        assert(slot.y >= strip.y and slot.y + slot.h <= strip.y + strip.h)
    end
    local first, second = table.unpack(edge_slots)
    if horizontal then
        assert(first.x + first.w == second.x)
        assert(first.x - strip.x == strip.x + strip.w - (second.x + second.w))
    else
        assert(first.y + first.h == second.y)
        assert(first.y - strip.y == strip.y + strip.h - (second.y + second.h))
    end

    local x, y = table.unpack(edge.drop)
    local edge_plan = model.drop_target(edge_state, "C", x, y, edge_area, edge_stage, edge_slots, edge.name)
    assert(edge_plan.action == "reorder" and edge_plan.slot == 1)
    local projected_edge, _, projected_cards, edge_target, edge_vacancy =
        model.project_drop(edge_state, "C", edge_area, edge_stage, edge_slots, edge_plan, edge.name, true)
    expect_roles(projected_edge, "A", "C", "B")
    assert(edge_target == projected_cards[1] and edge_vacancy == second and edge_target.label.rows == 2)
    assert(model.drop(edge_state, "C", x, y, edge_area, edge_stage, edge_slots, edge.name))
    expect_roles(edge_state, "A", "C", "B")

    assert(model.drop(edge_state, "C", edge_stage.x, edge_stage.y, edge_area, edge_stage, edge_slots, edge.name))
    assert(model.join(edge_state, "B", edge_stage))
    local empty_stage, empty_slots, empty_strip = model.geometry(edge_area, 0, edge.name, model.label_rows(edge_state))
    expect_rect(empty_strip, table.unpack(edge.strip))
    assert(#empty_slots == 0 and model.label_rows(edge_state) == 0)
    edge_plan = model.drop_target(edge_state, "B", x, y, edge_area, empty_stage, empty_slots, edge.name)
    assert(edge_plan.action == "shelve")
    projected_edge, _, projected_cards, edge_target =
        model.project_drop(edge_state, "B", edge_area, empty_stage, empty_slots, edge_plan, edge.name, true)
    expect_members(projected_edge.stage, "A", "A", "C")
    expect_members(projected_edge.cards[1], "B", "B")
    assert(edge_target == projected_cards[1] and edge_target.label.rows == 2)
    assert(model.drop(edge_state, "B", x, y, edge_area, empty_stage, empty_slots, edge.name))
    expect_members(edge_state.stage, "A", "A", "C")
    expect_members(edge_state.cards[1], "B", "B")
    assert(model.promote(edge_state, "B"))
    assert(model.label_rows(edge_state) == 3)
    local grouped_stage, grouped_slots = model.geometry(edge_area, 1, edge.name, model.label_rows(edge_state))
    assert(grouped_slots[1].label.rows == 3)
    edge_plan = model.drop_target(edge_state, "B", x, y, edge_area, grouped_stage, grouped_slots, edge.name)
    projected_edge, _, projected_cards, edge_target =
        model.project_drop(edge_state, "B", edge_area, grouped_stage, grouped_slots, edge_plan, edge.name, true)
    expect_members(projected_edge.stage, "A", "A", "C")
    expect_members(projected_edge.cards[1], "B", "B")
    assert(edge_target == projected_cards[1] and edge_target.label.rows == 2)
end

local crowded_area = { x = 0, y = 0, w = 300, h = 200 }
local _, crowded = model.geometry(crowded_area, 8, "right", 3)
assert(crowded[1].label.rows == 1 and crowded[1].thumbnail.h > 0)
_, crowded = model.geometry(crowded_area, 10, "right", 3)
assert(crowded[1].label.h == 0 and crowded[1].thumbnail.h == crowded[1].h)

local history = model.new()
local ids = { "A", "B", "C", "D" }
model.reconcile(history, ids, "A")
assert(not model.undo(history, ids))
assert(model.record(history, model.join, "B", group_area))
assert(model.record(history, model.resize_stage, "A", group_area, 48, 0, 1, 0))
local resized_width = history.stage.frames.A.w
assert(model.record(history, model.toggle_split))
assert(not model.record(history, model.promote, "A"))
assert(model.undo(history, ids))
assert(history.stage.frames.A.w == resized_width)
expect_members(history.stage, "B", "A", "B")
assert(not model.undo(history, ids))

assert(model.record(history, model.promote, "C"))
assert(model.record(history, model.split, "B"))
assert(model.undo(history, ids))
expect_members(history.cards[1], "B", "A", "B")
assert(history.cards[1].frames.A.w == resized_width)

assert(model.record(history, model.promote, "A"))
local remaining = { "B", "D", "E" }
model.reconcile(history, remaining, "E")
assert(model.undo(history, remaining))
expect_roles(history, "B", "D", "E")
assert(not history.stage.frames)

assert(model.record(history, model.reorder, "E", 1))
assert(model.undo(history, remaining))
expect_roles(history, "B", "D", "E")

assert(model.record(history, model.promote, "D"))
model.reconcile(history, { "F" }, "F")
assert(not model.undo(history, { "F" }))
expect_roles(history, "F")

local resize_area = { x = 75, y = 90, w = 800, h = 600 }
local hide_empty = { size = 180, collapse = true }
for _, edge in ipairs({ "left", "right", "top", "bottom" }) do
    local horizontal = edge == "top" or edge == "bottom"
    local size_field = horizontal and "h" or "w"
    local axis = horizontal and "y" or "x"
    local state = model.new()
    model.reconcile(state, { "A", "B" }, "A")
    local original_stage = model.geometry(resize_area, 1, edge, 0, hide_empty)
    assert(model.join(state, "B", original_stage))

    local stage, empty_slots, strip = model.geometry(resize_area, 0, edge, 0, hide_empty)
    assert(stage.x == resize_area.x and stage.y == resize_area.y)
    assert(stage.w == resize_area.w and stage.h == resize_area.h)
    assert(strip[size_field] == 0)
    local handle = model.collapsed_handle(resize_area, edge)
    local far_edge = edge == "bottom" or edge == "right"
    assert(handle[size_field] == 6)
    assert(handle[axis] == resize_area[axis] + (far_edge and resize_area[size_field] - 6 or 0))

    local permanent_stage, _, permanent_strip = model.geometry(resize_area, 0, edge, nil, { size = 180 })
    assert(permanent_strip[size_field] == 180)
    assert(permanent_stage[size_field] == resize_area[size_field] - 180)
    assert(permanent_stage[axis] == original_stage[axis])
    local x, y = permanent_strip.x + permanent_strip.w / 2, permanent_strip.y + permanent_strip.h / 2
    local plan = model.drop_target(state, "B", x, y, resize_area, stage, empty_slots, edge, hide_empty)
    assert(plan and plan.action == "shelve")
    local projected, projected_stage, _, target =
        model.project_drop(state, "B", resize_area, stage, empty_slots, plan, edge, true, hide_empty)
    assert(projected_stage[size_field] == permanent_stage[size_field] and target)
    assert(model.drop(state, "B", x, y, resize_area, stage, empty_slots, edge, hide_empty))
    expect_roles(state, "A", "B")
    expect_roles(projected, "A", "B")

    assert(model.strip_thickness(resize_area, edge, 1) == 64)
    assert(model.strip_thickness(resize_area, edge, 1000) == resize_area[size_field] * 0.45)
end

print("Shelf model tests passed")

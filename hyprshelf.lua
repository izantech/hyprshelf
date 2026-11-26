-- The layout adapter follows Omarchy Stage. See THIRD_PARTY_NOTICES.md.
local existing = package.loaded.hyprshelf
if type(existing) == "table" then
    return existing
end

local directory = debug.getinfo(1, "S").source:match("^@(.*/)") or ""
local model = dofile(directory .. "shelf/model.lua")
local layout_name = "lua:hyprshelf"
local card_tag = "hyprshelf-card"
local refresh_message = "hyprshelf-refresh"
local enabled = {}
local rules = {}
local Shelf = {}

local focus_keybind = 1 << 1
local focus_dispatch = 1 << 2
local focus_click = 1 << 4
local focus_switch_soft = 1 << 8
local focus_switch_hard = 1 << 9

local function selector(workspace)
    return workspace.id and tostring(workspace.id) or "name:" .. workspace.addressable_name
end

local function get_entry(workspace)
    if not workspace or workspace.special or not workspace.addressable_name then
        return
    end
    local entry = enabled[selector(workspace)]
    if entry and entry.workspace == workspace then
        return entry
    end
end

local function is_eligible(window)
    return window and window.mapped and not window.floating and not window.pinned and window.stable_id
end

local function tag_card(window, present)
    if window.mapped then
        hl.dispatch(hl.dsp.window.tag({
            window = window,
            tag = (present and "+" or "-") .. card_tag,
        }))
    end
end

local function renderer()
    local plugin = hl.plugin and hl.plugin.hyprshelf
    if plugin and plugin.loaded then return plugin end
end

local function place_card(target, box, full_width, full_height, plugin)
    if not plugin then
        target:place(box)
        return
    end
    local live = plugin.set(target.window.address, full_width, full_height)
    target:place(box)
    if not live then return end
    local size = target.window.size
    local scale = math.min(size.x / full_width, size.y / full_height)
    if scale <= 0 then return end
    local dx = math.max(0, size.x - full_width * scale)
    local dy = math.max(0, size.y - full_height * scale)
    if dx >= 1 or dy >= 1 then
        target:place({ x = box.x + dx / 2, y = box.y + dy / 2, w = box.w - dx, h = box.h - dy })
    end
end

local function fit_group(slot, stage)
    local scale = math.min(slot.w / stage.w, slot.h / stage.h)
    local w, h = stage.w * scale, stage.h * scale
    return { x = slot.x + (slot.w - w) / 2, y = slot.y + (slot.h - h) / 2, w = w, h = h }
end

hl.window_rule({
    name = card_tag,
    match = { tag = card_tag },
    no_follow_mouse = true,
})

hl.layout.register("hyprshelf", {
    recalculate = function(ctx)
        local ids, targets, windows = {}, {}, {}
        local workspace
        for _, target in ipairs(ctx.targets) do
            local window = target.window
            if is_eligible(window) and window.workspace then
                local id = window.stable_id
                ids[#ids + 1] = id
                targets[id] = target
                windows[id] = window
                workspace = window.workspace
            end
        end

        local entry = get_entry(workspace)
        if not entry then
            for index, target in ipairs(ctx.targets) do
                target:place(ctx:column(index, #ctx.targets))
            end
            return
        end

        table.sort(ids)
        if workspace.tiled_layout == entry.previous_layout then
            -- Hyprland adds the existing targets one by one when changing layouts.
            entry.state = model.new()
        end
        model.reconcile(entry.state, ids, entry.initial_focus)
        local stage, cards = model.geometry(ctx.area, #entry.state.cards)
        local plugin = renderer()
        local stage_boxes = model.placements(entry.state.stage, stage)
        local stage_window = windows[entry.state.stage.focus]
        local next_cards = {}
        for _, id in ipairs(entry.state.stage.members) do
            if plugin then plugin.stage(windows[id].address, #entry.state.stage.members > 1) end
            targets[id]:place(stage_boxes[id])
            local size = windows[id].size
            entry.stage_sizes[id] = { set = entry.state.stage, w = size.x, h = size.y,
                inset_w = stage_boxes[id].w - size.x, inset_h = stage_boxes[id].h - size.y,
                area_w = ctx.area.w, area_h = ctx.area.h, count = #entry.state.stage.members }
        end
        for slot, card in ipairs(entry.state.cards) do
            local bounds = cards[slot]
            if plugin and #card.members > 1 then bounds = fit_group(bounds, stage) end
            local boxes = model.placements(card, bounds)
            local restored = model.placements(card, stage)
            for _, id in ipairs(card.members) do
                local saved = entry.stage_sizes[id]
                local reference = saved or entry.stage_sizes[entry.state.stage.focus]
                local w, h = restored[id].w - reference.inset_w, restored[id].h - reference.inset_h
                if saved and saved.set == card and saved.count == #card.members
                    and saved.area_w == ctx.area.w and saved.area_h == ctx.area.h then
                    w, h = saved.w, saved.h
                end
                place_card(targets[id], boxes[id], math.max(1, w), math.max(1, h), plugin)
                next_cards[id] = windows[id]
                if not entry.cards[id] then tag_card(windows[id], true) end
            end
        end
        for id, window in pairs(entry.cards) do
            if not next_cards[id] then tag_card(window, false) end
        end
        for id, window in pairs(entry.windows) do
            if not windows[id] then
                entry.stage_sizes[id] = nil
                if plugin and window.mapped and window.workspace == workspace then plugin.clear(window.address) end
            end
        end
        entry.area, entry.stage_area, entry.slots = ctx.area, stage, cards
        entry.stage_window, entry.windows, entry.cards = stage_window, windows, next_cards
    end,

    layout_msg = function(_, message)
        return message == refresh_message
    end,
})

local function disable(key, entry)
    enabled[key] = nil
    local plugin = renderer()
    if plugin then
        for _, window in pairs(entry.windows) do
            if window.mapped then plugin.clear(window.address) end
        end
    end
    for _, window in pairs(entry.cards) do
        tag_card(window, false)
    end
    entry.rule:set_enabled(false)
end

local function discard_removed_workspaces()
    for key, entry in pairs(enabled) do
        if not entry.workspace.addressable_name then
            disable(key, entry)
        end
    end
end

local function sweep_soon()
    hl.timer(discard_removed_workspaces, { timeout = 1, type = "oneshot" })
end

hl.on("workspace.removed", sweep_soon)
hl.on("workspace.active", sweep_soon)
hl.on("workspace.created_early", discard_removed_workspaces)

hl.on("config.unload", function()
    for key, entry in pairs(enabled) do
        disable(key, entry)
    end
end)

local function reconcile_departure(window, destination)
    local id = window and window.stable_id
    if not id then
        return
    end
    for _, entry in pairs(enabled) do
        if entry.workspace ~= destination then
            if entry.cards[id] then
                entry.cards[id] = nil
                tag_card(window, false)
            end
            if entry.stage_window == window then
                local refocus = not destination and window == hl.get_active_window()
                hl.timer(function()
                    local workspace = entry.workspace
                    if get_entry(workspace) == entry then
                        if entry.stage_window == window then
                            -- Hyprland skips the layout callback when its last target leaves.
                            entry.state = model.new()
                            entry.initial_focus = nil
                            entry.stage_window = nil
                            entry.windows, entry.cards, entry.stage_sizes = {}, {}, {}
                        elseif refocus and entry.stage_window ~= hl.get_active_window()
                            and workspace == hl.get_active_workspace() and not hl.get_active_special_workspace()
                            and not workspace.has_fullscreen and is_eligible(entry.stage_window) then
                            hl.dispatch(hl.dsp.focus({ window = entry.stage_window }))
                        end
                    end
                    discard_removed_workspaces()
                end, { timeout = 1, type = "oneshot" })
            end
        end
    end
end

hl.on("window.close", reconcile_departure)
hl.on("window.move_to_workspace", reconcile_departure)

local function visible_entry(monitor)
    if not monitor or monitor.active_special_workspace then return end
    local workspace = monitor.active_workspace
    if workspace and workspace.tiled_layout == layout_name and not workspace.has_fullscreen then
        return get_entry(workspace)
    end
end

local function refresh(entry, changed)
    if not changed then return false end
    if hl.get_active_workspace() ~= entry.workspace then
        hl.dispatch(hl.dsp.focus({ workspace = selector(entry.workspace) }))
    end
    hl.dispatch(hl.dsp.layout(refresh_message))
    local focus = entry.windows[entry.state.stage.focus]
    if is_eligible(focus) and hl.get_active_window() ~= focus then
        local plugin = renderer()
        if plugin and plugin.focus_stage then
            plugin.focus_stage(focus.address)
        else
            hl.dispatch(hl.dsp.focus({ window = focus }))
        end
    end
    return true
end

local function card_at_pointer(entry)
    local point = hl.get_cursor_pos()
    if point then
        for id, window in pairs(entry.cards) do
            local pos, size = window.at, window.size
            if pos and size and point.x >= pos.x and point.x < pos.x + size.x
                and point.y >= pos.y and point.y < pos.y + size.y then
                return id
            end
        end
    end
end

function Shelf.join()
    local entry = visible_entry(hl.get_monitor_at_cursor())
    return entry and refresh(entry, model.join(entry.state, card_at_pointer(entry), entry.stage_area))
end

function Shelf.split()
    local entry = visible_entry(hl.get_monitor_at_cursor())
    return entry and refresh(entry, model.split(entry.state, card_at_pointer(entry)))
end

function Shelf.shelve()
    local entry, window = visible_entry(hl.get_active_monitor()), hl.get_active_window()
    return entry and window and refresh(entry, model.shelve(entry.state, window.stable_id))
end

local gesture
function Shelf.pointer_button(address, pressed, x, y, modifiers, moved, button)
    if pressed then
        gesture = nil
        local entry = visible_entry(hl.get_monitor_at(x, y))
        if not entry then return end
        for id, window in pairs(entry.windows) do
            if window.address == address then
                gesture = { entry = entry, address = address, id = id, ctrl = modifiers & 4 ~= 0 }
                break
            end
        end
        return
    end

    local press = gesture
    gesture = nil
    if not press or press.address ~= address then return end
    local entry, id = press.entry, press.id
    if visible_entry(hl.get_monitor_at(x, y)) ~= entry or not entry.windows[id] then return end
    local state = entry.state
    local changed
    if moved then return end
    if press.ctrl then
        changed = model.join(state, id, entry.stage_area)
    elseif model.is_card(state, id) then
        changed = model.promote(state, id)
    end
    refresh(entry, changed)
end

hl.on("window.active", function(window, reason)
    local deliberate = reason & (focus_keybind | focus_dispatch | focus_click | focus_switch_soft | focus_switch_hard) ~= 0
    if not window or not window.mapped then
        return
    end

    local workspace = window.workspace
    local entry = get_entry(workspace)
    if not entry or workspace.tiled_layout ~= layout_name or workspace.has_fullscreen then
        return
    end
    local activated = window
    local plugin = renderer()
    if window.floating and plugin and not window.pinned then
        local seen = {}
        while window and window.floating and not seen[window.address] do
            seen[window.address] = true
            local parent = plugin.parent(window.address)
            window = parent and hl.get_window("address:" .. parent)
        end
        deliberate = true
    end
    if not is_eligible(window) or window.workspace ~= workspace then return end
    if model.focus_stage(entry.state, window.stable_id) then
        entry.stage_window = window
    end
    if not deliberate or not entry.cards[window.stable_id] then
        return
    end

    -- Refocus can emit another event while the compositor is processing the click.
    hl.timer(function()
        if get_entry(workspace) ~= entry or workspace.tiled_layout ~= layout_name or workspace.has_fullscreen
            or hl.get_active_workspace() ~= workspace or hl.get_active_special_workspace()
            or hl.get_active_window() ~= activated then
            return
        end
        if model.promote(entry.state, window.stable_id) then
            hl.dispatch(hl.dsp.layout(refresh_message))
        end
    end, { timeout = 1, type = "oneshot" })
end)

function Shelf.toggle()
    local workspace = hl.get_active_workspace()
    if not workspace or workspace.special or hl.get_active_special_workspace() then
        return
    end

    local key = selector(workspace)
    local entry = enabled[key]
    if entry then
        disable(key, entry)
        if entry.workspace == workspace then
            return
        end
    end

    local previous_layout = workspace.tiled_layout
    if not previous_layout or previous_layout == "unknown" or previous_layout == layout_name then
        return
    end
    local active = hl.get_active_window()
    entry = {
        workspace = workspace,
        previous_layout = previous_layout,
        initial_focus = is_eligible(active) and active.workspace == workspace and active.stable_id or nil,
        state = model.new(),
        cards = {},
        windows = {},
        stage_sizes = {},
    }
    enabled[key] = entry
    if not rules[key] then
        -- The selector trims whitespace, while rule merging compares raw selectors.
        rules[key] = hl.workspace_rule({ workspace = key .. "\t", layout = layout_name })
    else
        rules[key]:set_enabled(true)
    end
    entry.rule = rules[key]
end

package.loaded.hyprshelf = Shelf
return Shelf

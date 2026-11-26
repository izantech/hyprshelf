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
        local stage_boxes = model.placements(entry.state.stage, stage)
        local stage_window = windows[entry.state.stage.focus]
        local next_cards = {}
        for _, id in ipairs(entry.state.stage.members) do
            targets[id]:place(stage_boxes[id])
        end
        for slot, card in ipairs(entry.state.cards) do
            local boxes = model.placements(card, cards[slot])
            for _, id in ipairs(card.members) do
                targets[id]:place(boxes[id])
                next_cards[id] = windows[id]
                if not entry.cards[id] then tag_card(windows[id], true) end
            end
        end
        for id, window in pairs(entry.cards) do
            if not next_cards[id] then tag_card(window, false) end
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
                            entry.windows, entry.cards = {}, {}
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
        hl.dispatch(hl.dsp.focus({ window = focus }))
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

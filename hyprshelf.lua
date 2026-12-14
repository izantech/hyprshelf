-- The layout adapter follows Omarchy Stage. See THIRD_PARTY_NOTICES.md.
local existing = package.loaded.hyprshelf
if type(existing) == "table" then
    return existing
end

local model, profiles = ...
if type(model) ~= "table" then
    local directory = debug.getinfo(1, "S").source:match("^@(.*/)") or ""
    model = dofile(directory .. "shelf/model.lua")
    profiles = dofile(directory .. "shelf/profiles.lua")
end
local layout_name = "lua:hyprshelf"
local card_tag = "hyprshelf-card"
local refresh_message = "hyprshelf-refresh"
local enabled = {}
local rules = {}
local Shelf = {}
local gesture

local focus_keybind = 1 << 1
local focus_dispatch = 1 << 2
local focus_click = 1 << 4
local focus_switch_soft = 1 << 8
local focus_switch_hard = 1 << 9

local function selector(workspace)
    if workspace.special then return workspace.addressable_name end
    return workspace.id and tostring(workspace.id) or "name:" .. workspace.addressable_name
end

local function visible_workspace(monitor)
    return monitor and (monitor.active_special_workspace or monitor.active_workspace)
end

local function state_directory()
    local base = os.getenv("XDG_STATE_HOME") or ""
    if base:sub(1, 1) ~= "/" then
        local home = os.getenv("HOME") or ""
        if home:sub(1, 1) ~= "/" then return end
        base = home .. "/.local/state"
    end
    return base .. "/hyprshelf"
end

local directory = state_directory()

local function hex(key)
    return (key:gsub(".", function(byte) return ("%02x"):format(byte:byte()) end))
end

local edges = { left = true, right = true, top = true, bottom = true }

local function preference_path(key, suffix)
    return hex(key):gsub(string.rep(".", 120), "%0/") .. suffix
end

local function read_preference(key, suffix)
    if not directory then return end
    local file = io.open(directory .. "/" .. preference_path(key, suffix), "r")
    if not file then return end
    local value = file:read(48)
    file:close()
    return value
end

local function saved_edge(key)
    local edge = read_preference(key, ".edge")
    return edges[edge] and edge or "left"
end

local function valid_size(size)
    return type(size) == "number" and size > 0 and size < math.huge
end

local function saved_strip_options(key)
    local size = tonumber(read_preference(key, ".size") or "")
    return { size = valid_size(size) and size or nil, collapse = read_preference(key, ".collapse") == "1" }
end

local function get_entry(workspace)
    if not workspace or not workspace.addressable_name then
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

local write_state

local function save_strip_preference(entry, suffix, value)
    local plugin = renderer()
    if plugin and plugin.save_strip_preference then
        return plugin.save_strip_preference(entry.key, suffix, value)
    end
    return write_state(preference_path(entry.key, "." .. suffix), value)
end

local function same_box(first, second)
    return first.x == second.x and first.y == second.y and first.w == second.w and first.h == second.h
end

local function reuse_placement(entry, id, box, width, height, grouped, native)
    local previous = entry.placements[id]
    -- Compositor relayouts can change gaps while keeping the same outer boxes.
    return entry.refreshing and previous and same_box(previous.box, box)
        and previous.width == width and previous.height == height
        and previous.grouped == grouped and previous.native == native
end

local function predicted_content(plugin, window, box)
    if plugin.content_box then
        return plugin.content_box(window.address, box.x, box.y, box.w, box.h)
    end
end

local function fitted_card_box(box, width, height, full_width, full_height, scale)
    scale = scale or math.min(width / full_width, height / full_height)
    if scale <= 0 then return box end
    local dx = math.max(0, width - full_width * scale)
    local dy = math.max(0, height - full_height * scale)
    if dx >= 1 or dy >= 1 then
        return { x = box.x + dx / 2, y = box.y + dy / 2, w = box.w - dx, h = box.h - dy }
    end
    return box
end

local function predicted_card_box(plugin, window, box, width, height, known_live, scale)
    local content, live = predicted_content(plugin, window, box)
    if content and width and (known_live or live) then
        return fitted_card_box(box, content.w, content.h, width, height, scale), content
    end
    return box, content
end

local function place_card(target, window, box, full_width, full_height, plugin, scale)
    if not plugin or not plugin.set(window.address, full_width, full_height) then
        target:place(box)
        return
    end
    local fitted, content = predicted_card_box(plugin, window, box, full_width, full_height, true, scale)
    target:place(fitted)
    if content then return end

    local size = window.size
    fitted = fitted_card_box(box, size.x, size.y, full_width, full_height)
    if fitted ~= box then
        target:place(fitted)
    end
end

local function fit_group(slot, stage)
    local scale = math.min(slot.w / stage.w, slot.h / stage.h)
    local w, h = stage.w * scale, stage.h * scale
    return { x = slot.x + (slot.w - w) / 2, y = slot.y + (slot.h - h) / 2, w = w, h = h }
end

local function card_boxes(card, slot, stage, plugin)
    slot = slot.thumbnail
    if plugin and #card.members > 1 then
        slot = fit_group(slot, stage)
    end
    return model.placements(card, slot)
end

local function card_viewport(entry, plugin, window, card, id, restored, area, active_id)
    local content = predicted_content(plugin, window, restored)
    if content then
        return math.max(1, content.w), math.max(1, content.h)
    end
    local saved = entry.stage_sizes[id]
    if saved and saved.set == card and saved.count == #card.members and same_box(saved.area, area) then
        return math.max(1, saved.w), math.max(1, saved.h)
    end
    local reference = saved or entry.stage_sizes[active_id]
    local inset_w, inset_h = 0, 0
    if reference then
        inset_w, inset_h = reference.inset_w, reference.inset_h
    end
    return math.max(1, restored.w - inset_w), math.max(1, restored.h - inset_h)
end

-- Grouped members share one scale so their previews stay aligned inside the card.
local function card_fit(entry, plugin, windows, card, boxes, stage, area, active_id)
    local restored, viewports = model.placements(card, stage), {}
    for _, id in ipairs(card.members) do
        local window = windows[id]
        if window then
            local w, h = card_viewport(entry, plugin, window, card, id, restored[id], area, active_id)
            viewports[id] = { w = w, h = h }
        end
    end
    if #card.members < 2 then return viewports end
    local scale
    for _, id in ipairs(card.members) do
        local viewport, window = viewports[id], windows[id]
        local content = viewport and predicted_content(plugin, window, boxes[id])
        if not content then return viewports end
        local member = math.min(content.w / viewport.w, content.h / viewport.h)
        scale = scale and math.min(scale, member) or member
    end
    return viewports, scale
end

local function publish_cards(entry, plugin, state, slots, strip, projected)
    if not plugin or not plugin.labels then return end
    local cards, labels = {}, {}
    for index, card in ipairs(state.cards) do
        local box = slots[index]
        local item = { focus = card.focus, x = box.x, y = box.y, w = box.w, h = box.h, members = {} }
        local label = box.label
        local caption = { x = label.x, y = label.y, w = label.w, h = label.h, rows = label.rows, members = {} }
        for _, id in ipairs(card.members) do
            local address = entry.windows[id].address
            item.members[#item.members + 1] = { id = id, address = address }
            caption.members[#caption.members + 1] = address
        end
        cards[index], labels[index] = item, caption
    end
    plugin.labels(entry.key, labels, projected)
    if strip then
        if #cards == 0 and entry.strip_options.collapse then
            strip = model.collapsed_handle(entry.area, entry.edge)
        end
        plugin.strip(entry.key, entry.edge, strip, cards, entry.strip_options.collapse)
    end
end

local function empty_strip(entry, area)
    if not area then return end
    entry.area = area
    local stage, slots, strip = model.geometry(area, 0, entry.edge, nil, entry.strip_options)
    entry.stage_area, entry.slots = stage, slots
    publish_cards(entry, renderer(), entry.state, slots, strip)
end

local function refresh_held_projection(entry)
    local press = gesture
    if not press or press.entry ~= entry or not press.pointer_x or press.pending then return end
    press.pending = true
    hl.timer(function()
        if gesture ~= press then return end
        press.pending = nil
        Shelf.pointer_motion(press.address, press.pointer_x, press.pointer_y, 0, 272)
    end, { timeout = 1, type = "oneshot" })
end

hl.window_rule({
    name = card_tag,
    match = { tag = card_tag },
    no_follow_mouse = true,
})

local layout = {
    recalculate = function(ctx, expected_workspace)
        local ids, targets, windows = {}, {}, {}
        local workspace
        for _, target in ipairs(ctx.targets) do
            local window = target.window
            local id = is_eligible(window)
            local member_workspace = id and window.workspace
            if member_workspace and (not expected_workspace or member_workspace == expected_workspace) then
                ids[#ids + 1] = id
                targets[id] = target
                windows[id] = window
                workspace = member_workspace
            end
        end

        if not workspace and #ctx.targets == 0 then
            local box = ctx.area
            local monitor = hl.get_monitor_at(box.x + box.w / 2, box.y + box.h / 2)
            local empty = monitor and get_entry(visible_workspace(monitor))
            if empty and not empty.state.stage then empty_strip(empty, box) end
        end
        local entry = get_entry(workspace)
        if not entry then
            if expected_workspace then return end
            for index, target in ipairs(ctx.targets) do
                target:place(ctx:column(index, #ctx.targets))
            end
            return
        end

        local same_members = entry.refreshing and #ids == entry.window_count
        if same_members then
            for _, id in ipairs(ids) do
                if not entry.windows[id] then
                    same_members = false
                    break
                end
            end
        end
        if not same_members then
            table.sort(ids)
            if workspace.tiled_layout == entry.previous_layout then
                -- Hyprland adds the existing targets one by one when changing layouts.
                entry.state = model.new()
            end
            model.reconcile(entry.state, ids, entry.initial_focus)
        end
        local area = ctx.area
        local plugin = renderer()
        local rows = plugin and plugin.labels and model.label_rows(entry.state) or 0
        local stage, cards, strip = model.geometry(area, #entry.state.cards, entry.edge, rows, entry.strip_options)
        local native = plugin ~= nil
        entry.context = not native and ctx or nil
        local stage_boxes = model.placements(entry.state.stage, stage)
        local stage_window = windows[entry.state.stage.focus]
        local next_cards = {}
        local stage_count = #entry.state.stage.members
        local grouped = stage_count > 1
        for _, id in ipairs(entry.state.stage.members) do
            local box = stage_boxes[id]
            local saved = entry.stage_sizes[id]
            if not saved or not reuse_placement(entry, id, box, nil, nil, grouped, native) then
                if plugin then plugin.stage(windows[id].address, grouped) end
                targets[id]:place(box)
                local size = windows[id].size
                saved = { w = size.x, h = size.y, inset_w = box.w - size.x, inset_h = box.h - size.y }
                entry.stage_sizes[id] = saved
                entry.placements[id] = { box = box, grouped = grouped, native = native }
            end
            saved.set, saved.area, saved.count = entry.state.stage, area, stage_count
        end
        for slot, card in ipairs(entry.state.cards) do
            local boxes = card_boxes(card, cards[slot], stage, plugin)
            local viewports, scale = {}, nil
            if native then
                viewports, scale = card_fit(entry, plugin, windows, card, boxes, stage, area, entry.state.stage.focus)
            end
            for _, id in ipairs(card.members) do
                local viewport = viewports[id]
                local w, h = viewport and viewport.w, viewport and viewport.h
                if not reuse_placement(entry, id, boxes[id], w, h, nil, native) then
                    place_card(targets[id], windows[id], boxes[id], w, h, plugin, scale)
                    entry.placements[id] = { box = boxes[id], width = w, height = h, native = native }
                end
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
                entry.placements[id] = nil
                if plugin and window.mapped and window.workspace == workspace then plugin.clear(window.address) end
            end
        end
        entry.area, entry.stage_area, entry.slots = area, stage, cards
        entry.stage_window, entry.windows, entry.cards, entry.window_count = stage_window, windows, next_cards, #ids
        publish_cards(entry, plugin, entry.state, cards, strip)
        refresh_held_projection(entry)
    end,

    layout_msg = function(ctx, message)
        if message == "togglesplit" then
            for _, target in ipairs(ctx.targets) do
                local entry = target.window and get_entry(target.window.workspace)
                if entry then
                    model.record(entry.state, model.toggle_split)
                    break
                end
            end
            return true
        end
        return message == refresh_message
    end,
}
hl.layout.register("hyprshelf", layout)

local function hide_drop_preview(press)
    if not press or not press.plan then return end
    press.plan = nil
    local plugin = renderer()
    if plugin and plugin.project then
        plugin.preview()
        plugin.vacancy()
        plugin.project({})
        local entry = press.entry
        if enabled[entry.key] then publish_cards(entry, plugin, entry.state, entry.slots) end
    end
end

local function disable(key, entry)
    enabled[key] = nil
    if gesture and gesture.entry == entry then
        hide_drop_preview(gesture)
        gesture = nil
    end
    local plugin = renderer()
    if plugin then
        if plugin.strip then plugin.strip(key) end
        if plugin.labels then plugin.labels(key, {}) end
        for _, window in pairs(entry.windows) do
            if window.mapped then plugin.clear(window.address) end
        end
    end
    for _, window in pairs(entry.cards) do
        tag_card(window, false)
    end
    rules[key]:set_enabled(false)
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
                            entry.windows, entry.cards, entry.stage_sizes, entry.placements = {}, {}, {}, {}
                            entry.window_count = 0
                            empty_strip(entry, entry.area)
                        elseif refocus and entry.stage_window ~= hl.get_active_window()
                            and workspace == visible_workspace(hl.get_active_monitor())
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
    local workspace = visible_workspace(monitor)
    if workspace and workspace.tiled_layout == layout_name and not workspace.has_fullscreen then
        return get_entry(workspace)
    end
end

local function refresh(entry, changed)
    if not changed then return false end
    if visible_workspace(hl.get_active_monitor()) ~= entry.workspace then
        hl.dispatch(hl.dsp.focus({ workspace = selector(entry.workspace) }))
    end
    entry.refreshing = true
    hl.dispatch(hl.dsp.layout(refresh_message))
    entry.refreshing = nil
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
        for index, slot in ipairs(entry.slots or {}) do
            if point.x >= slot.x and point.x < slot.x + slot.w and point.y >= slot.y and point.y < slot.y + slot.h then
                return entry.state.cards[index].focus
            end
        end
    end
end

local function refresh_strip(entry)
    if not entry.state.stage then
        empty_strip(entry, entry.area)
    else
        entry.refreshing = true
        local plugin = renderer()
        local stage = entry.windows[entry.state.stage.focus]
        if plugin and plugin.refresh_window and is_eligible(stage) then
            plugin.refresh_window(stage.address)
        elseif visible_workspace(hl.get_active_monitor()) == entry.workspace then
            hl.dispatch(hl.dsp.layout(refresh_message))
        end
        entry.refreshing = nil
    end
    return true
end

local function change_edge(entry, edge)
    if not edges[edge] then return false end
    if entry.edge == edge then return true end
    local plugin = renderer()
    if plugin and plugin.save_edge then plugin.save_edge(entry.key, edge) end
    entry.edge = edge
    return refresh_strip(entry)
end

function Shelf.strip_size(size)
    local entry = visible_entry(hl.get_active_monitor())
    if not entry or (size ~= nil and not valid_size(size)) then return false end
    if not save_strip_preference(entry, "size", size and tostring(size) or "auto") then return false end
    entry.strip_options.size = size
    return refresh_strip(entry)
end

local function set_collapse(entry, collapse)
    if not save_strip_preference(entry, "collapse", collapse and "1" or "0") then return false end
    entry.strip_options.collapse = collapse
    return refresh_strip(entry)
end

function Shelf.collapse_empty(collapse)
    local entry = visible_entry(hl.get_active_monitor())
    if not entry or type(collapse) ~= "boolean" then return false end
    return set_collapse(entry, collapse)
end

function Shelf.resize_strip(key, size, phase)
    local entry = enabled[key]
    if not entry then return end
    if phase == "cancel" then
        if not entry.resizing then return end
        entry.strip_options.size = entry.resizing.size
        entry.resizing = nil
        return refresh_strip(entry)
    end
    if visible_entry(entry.workspace.monitor) ~= entry or not entry.area or not valid_size(size) then return end
    if not entry.resizing then entry.resizing = { size = entry.strip_options.size } end
    size = model.strip_thickness(entry.area, entry.edge, size)
    if phase == "finish" then
        if not save_strip_preference(entry, "size", tostring(size)) then size = entry.resizing.size end
        entry.resizing = nil
    end
    if entry.strip_options.size == size then return true end
    entry.strip_options.size = size
    return refresh_strip(entry)
end

function Shelf.position(edge)
    local entry = visible_entry(hl.get_active_monitor())
    return entry and change_edge(entry, edge)
end

function Shelf.menu_action(key, action, ids, argument)
    local entry = enabled[key]
    if not entry or visible_entry(entry.workspace.monitor) ~= entry then return end
    if action == "collapse" then return set_collapse(entry, not entry.strip_options.collapse) end
    if #ids == 0 then
        if action == "position" then change_edge(entry, argument) end
        return
    end
    for _, card in ipairs(entry.state.cards) do
        if #card.members == #ids and card.members[1] == ids[1] then
            for index, id in ipairs(ids) do
                local window = entry.windows[id]
                if card.members[index] ~= id or not is_eligible(window) or window.workspace ~= entry.workspace then return end
            end
            if action == "position" then return change_edge(entry, argument) end
            if action == "show" then return refresh(entry, model.record(entry.state, model.promote, card.focus)) end
            if action == "join" then return refresh(entry, model.record(entry.state, model.join, card.focus, entry.stage_area)) end
            if action == "split" then return refresh(entry, model.record(entry.state, model.split, card.focus)) end
            if action == "close" or action == "close_group" then
                for _, id in ipairs(ids) do
                    if action == "close_group" or argument == id or (#ids == 1 and argument == nil) then
                        hl.dispatch(hl.dsp.window.close({ window = entry.windows[id] }))
                    end
                end
            end
            return
        end
    end
end

function Shelf.activate(index)
    if type(index) ~= "number" or index < 1 or index % 1 ~= 0 then return false end
    local entry = visible_entry(hl.get_active_monitor())
    local card = entry and entry.state.cards[index]
    local id = card and card.focus
    local window = id and entry.windows[id]
    if not is_eligible(window) or window.workspace ~= entry.workspace then return false end
    return refresh(entry, model.record(entry.state, model.promote, id))
end

function Shelf.join()
    local entry = visible_entry(hl.get_monitor_at_cursor())
    local id = entry and card_at_pointer(entry)
    if id then
        return refresh(entry, model.record(entry.state, model.join, id, entry.stage_area))
    end
end

function Shelf.split()
    local entry = visible_entry(hl.get_monitor_at_cursor())
    return entry and refresh(entry, model.record(entry.state, model.split, card_at_pointer(entry)))
end

function Shelf.shelve()
    local entry, window = visible_entry(hl.get_active_monitor()), hl.get_active_window()
    return entry and window and refresh(entry, model.record(entry.state, model.shelve, window.stable_id))
end

function Shelf.undo()
    local entry = visible_entry(hl.get_active_monitor())
    if not entry or not entry.state.previous then return false end
    local ids = {}
    for id, window in pairs(entry.windows) do
        if is_eligible(window) and window.workspace == entry.workspace then
            ids[#ids + 1] = id
        end
    end
    table.sort(ids)
    return refresh(entry, model.undo(entry.state, ids))
end

local function intersects(first, second)
    return first.x < second.x + second.w and second.x < first.x + first.w
        and first.y < second.y + second.h and second.y < first.y + first.h
end

local function union(first, second)
    if not first then return second end
    local x, y = math.min(first.x, second.x), math.min(first.y, second.y)
    local right = math.max(first.x + first.w, second.x + second.w)
    local bottom = math.max(first.y + first.h, second.y + second.h)
    return { x = x, y = y, w = right - x, h = bottom - y }
end

local function current_content(window)
    local at, size = window.at, window.size
    if at and size then
        return { x = at.x, y = at.y, w = size.x, h = size.y }
    end
end

local function project_window(preview, entry, plugin, id, box, focused, width, height, scale)
    local window, previous = entry.windows[id], entry.placements[id]
    if not window or not previous then return end
    local current = current_content(window)
    if not current then return end
    local fitted, content = predicted_card_box(plugin, window, box, width, height, false, scale)
    if fitted ~= box then
        content = predicted_content(plugin, window, fitted) or content
    end
    content = content or {
        x = box.x + current.x - previous.box.x,
        y = box.y + current.y - previous.box.y,
        w = math.max(1, box.w + current.w - previous.box.w),
        h = math.max(1, box.h + current.h - previous.box.h),
    }
    if preview.moved[id] then
        preview.target = union(preview.target, content)
        preview.targets[#preview.targets + 1] = { window.address, content.x, content.y, content.w, content.h, focused }
    end
    if id == preview.dragged then return end
    if preview.vacancy and intersects(preview.vacancy, content) then
        preview.vacancy = nil
    end
    if not same_box(current, content) or focused ~= (preview.active == window) then
        preview.rows[#preview.rows + 1] = { window.address, content.x, content.y, content.w, content.h, focused }
    end
end

function Shelf.pointer_motion(address, x, y, _, button)
    local press = gesture
    if not press or press.address ~= address or button ~= 272 then return end
    press.pointer_x, press.pointer_y = x, y
    local plugin = renderer()
    if not plugin or not plugin.project then return end
    local entry, id = press.entry, press.id
    if visible_entry(hl.get_monitor_at(x, y)) ~= entry or not entry.windows[id] then
        hide_drop_preview(press)
        return
    end
    local plan = model.drop_target(entry.state, id, x, y, entry.area, entry.stage_area, entry.slots, entry.edge, entry.strip_options)
    if not plan then
        hide_drop_preview(press)
        return
    end
    local previous = press.plan
    if previous and press.area == entry.area and press.focus == entry.state.stage.focus and previous.action == plan.action
        and previous.slot == plan.slot and previous.source == plan.source then
        return
    end
    local projected, stage, cards, target, vacancy = model.project_drop(
        entry.state, id, entry.area, entry.stage_area, entry.slots, plan, entry.edge, plugin.labels ~= nil, entry.strip_options)
    publish_cards(entry, plugin, projected, cards, nil, true)
    local dragged_members = plan.source and entry.state.cards[plan.source].members or { id }
    local preview = { moved = {}, dragged = id, active = hl.get_active_window(), rows = {}, targets = {} }
    for _, member in ipairs(dragged_members) do
        preview.moved[member] = true
        local window = entry.windows[member]
        local content = window and current_content(window)
        if content then preview.vacancy = union(preview.vacancy, content) end
    end
    preview.vacancy = preview.vacancy or vacancy
    local focus = projected.stage.focus
    for member, box in pairs(model.placements(projected.stage, stage)) do
        project_window(preview, entry, plugin, member, box, member == focus)
    end
    for slot, card in ipairs(projected.cards) do
        local boxes = card_boxes(card, cards[slot], stage, plugin)
        local viewports, scale = card_fit(entry, plugin, entry.windows, card, boxes, stage, entry.area, focus)
        for member, box in pairs(boxes) do
            local viewport = viewports[member]
            if viewport then
                project_window(preview, entry, plugin, member, box, false, viewport.w, viewport.h, scale)
            end
        end
    end
    target = preview.target or target
    vacancy = preview.vacancy
    if plugin.preview_boxes and #preview.targets > 0 then
        plugin.preview_boxes(preview.targets)
    else
        plugin.preview(target.x, target.y, target.w, target.h, address, focus == id)
    end
    if vacancy then
        plugin.vacancy(vacancy.x, vacancy.y, vacancy.w, vacancy.h)
    else
        plugin.vacancy()
    end
    plugin.project(preview.rows)
    press.plan, press.area = plan, entry.area
    press.focus = entry.state.stage.focus
end

function Shelf.pointer_button(address, pressed, x, y, modifiers, moved, button)
    if pressed then
        gesture = nil
        local entry = visible_entry(hl.get_monitor_at(x, y))
        if not entry then return end
        for id, window in pairs(entry.windows) do
            if window.address == address then
                local pos, size = window.at, window.size
                gesture = { entry = entry, address = address, id = id, x = x, y = y, ctrl = modifiers & 4 ~= 0,
                    edge_x = x < pos.x + size.x / 2 and -1 or 1,
                    edge_y = y < pos.y + size.y / 2 and -1 or 1 }
                break
            end
        end
        return
    end

    local press = gesture
    gesture = nil
    if not press or press.address ~= address then return end
    local entry, id = press.entry, press.id
    local window = entry.windows[id]
    if not window or window.workspace ~= entry.workspace then return end
    local monitor = hl.get_monitor_at(x, y)
    if monitor ~= entry.workspace.monitor then
        hide_drop_preview(press)
        local destination = visible_workspace(monitor)
        if moved and button == 272 and destination and visible_entry(entry.workspace.monitor) == entry then
            hl.dispatch(hl.dsp.window.move({ window = window, workspace = selector(destination), follow = true }))
        end
        return
    end
    if visible_entry(monitor) ~= entry then return end
    local state = entry.state
    local changed
    if button == 273 then
        changed = moved and model.record(state, model.resize_stage, id, entry.stage_area, x - press.x, y - press.y,
            press.edge_x, press.edge_y)
    elseif moved then
        changed = model.record(state, model.drop, id, x, y, entry.area, entry.stage_area, entry.slots, entry.edge, entry.strip_options)
    elseif press.ctrl then
        changed = model.record(state, model.join, id, entry.stage_area)
    elseif model.is_card(state, id) then
        changed = model.record(state, model.promote, id)
    end
    if not refresh(entry, changed) then hide_drop_preview(press) end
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
            or visible_workspace(hl.get_active_monitor()) ~= workspace
            or hl.get_active_window() ~= activated then
            return
        end
        if model.record(entry.state, model.promote, window.stable_id) then
            hl.dispatch(hl.dsp.layout(refresh_message))
        end
    end, { timeout = 1, type = "oneshot" })
end)

function Shelf.show(address)
    if type(address) ~= "string" then return false end
    address = address:gsub("^address:", ""):lower()
    if not address:match("^0x%x+$") then return false end
    local window = hl.get_window("address:" .. address)
    local id = is_eligible(window)
    local entry = id and get_entry(window.workspace)
    if not entry or window.workspace.tiled_layout ~= layout_name or not model.record(entry.state, model.promote, id) then
        return false
    end

    entry.refreshing = true
    local plugin = renderer()
    if plugin then
        plugin.refresh_window(window.address)
    elseif entry.context then
        layout.recalculate(entry.context, entry.workspace)
    end
    entry.refreshing = nil
    return true
end

local function normal_layout(workspace)
    local layout = workspace.tiled_layout
    if layout and layout ~= "unknown" and layout ~= layout_name then return layout end
end

local function enable(workspace)
    local key = selector(workspace)
    local entry = enabled[key]
    if entry and entry.workspace == workspace then return end

    local previous_layout = normal_layout(workspace)
    if not previous_layout then return end
    if entry then disable(key, entry) end
    local active = hl.get_active_window()
    entry = {
        key = key,
        edge = saved_edge(key),
        strip_options = saved_strip_options(key),
        workspace = workspace,
        previous_layout = previous_layout,
        initial_focus = is_eligible(active) and active.workspace == workspace and active.stable_id or nil,
        state = model.new(),
        cards = {},
        windows = {},
        stage_sizes = {},
        placements = {},
    }
    enabled[key] = entry
    if not rules[key] then
        -- The selector trims whitespace, while rule merging compares raw selectors.
        rules[key] = hl.workspace_rule({ workspace = key .. "\t", layout = layout_name })
    else
        rules[key]:set_enabled(true)
    end
    local plugin = renderer()
    if not entry.state.stage and plugin and plugin.work_area then empty_strip(entry, plugin.work_area(key)) end
end

local function shell_quote(value)
    return "'" .. value:gsub("'", "'\\''") .. "'"
end

function write_state(filename, data)
    if not directory then return false end
    local state_file = directory .. "/" .. filename
    local parent = state_file:match("^(.+)/")
    local pipe = io.popen("mkdir -p -- " .. shell_quote(parent)
        .. " && mktemp -- " .. shell_quote(parent .. "/.preference-XXXXXX"))
    if not pipe then return false end
    local temporary = pipe:read("*l")
    pipe:close()
    if not temporary then return false end
    local file = io.open(temporary, "w")
    local written = file and file:write(data)
    local closed = file and file:close()
    if written and closed and os.rename(temporary, state_file) then return true end
    os.remove(temporary)
    return false
end

local profile = profiles.open(directory, function(filename, data)
    local plugin = renderer()
    if plugin and plugin.save_profile_state then return plugin.save_profile_state(filename, data) end
    return write_state(filename, data)
end, hex)

local function restore()
    if not next(profile.keys) then return end
    for _, workspace in ipairs(hl.get_workspaces()) do
        if workspace.addressable_name and profile.keys[selector(workspace)] then enable(workspace) end
    end
end

local restore_pending
local function restore_soon()
    if restore_pending then return end
    restore_pending = true
    hl.timer(function()
        restore_pending = nil
        restore()
    end, { timeout = 1, type = "oneshot" })
end

hl.on("config.reloaded", restore_soon)
hl.on("workspace.created", restore_soon)
hl.on("monitor.layout_changed", restore_soon)

function Shelf.profile(...)
    if select("#", ...) == 0 then return profile.name end
    local target = ...
    if target == profile.name then return true end
    if not profile.switch(target) then return false end
    for key, entry in pairs(enabled) do
        if not profile.keys[key] then disable(key, entry) end
    end
    restore()
    return true
end

function Shelf.toggle(monitor)
    local workspace = visible_workspace(monitor or hl.get_active_monitor())
    if not workspace or not workspace.addressable_name then return end
    local key = selector(workspace)
    local previous = profile.keys[key]
    local entry = get_entry(workspace)
    if not previous and not entry and not normal_layout(workspace) then return end

    if not profile.toggle(key) then
        error("unable to save enabled Shelf workspaces")
    end
    if profile.keys[key] then
        enable(workspace)
    elseif entry then
        disable(key, entry)
    end
end

restore_soon()

package.loaded.hyprshelf = Shelf
return Shelf

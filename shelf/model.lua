local model = {}

local function singleton(id)
    return { members = { id }, focus = id }
end

local function member_index(set, id)
    if set then
        for index, member in ipairs(set.members) do
            if member == id then
                return index
            end
        end
    end
end

local function card_index(state, id)
    for index, card in ipairs(state.cards) do
        if member_index(card, id) then
            return index
        end
    end
end

local function remove_member(set, index)
    local id = table.remove(set.members, index)
    if set.focus == id then
        set.focus = set.members[1]
    end
    if #set.members <= 1 then
        set.frames = nil
    elseif set.frames then
        set.frames[id] = nil
    end
end

local function fit_remaining_frames(set)
    if not set.frames then
        return
    end
    local left, top, right, bottom = 1, 1, 0, 0
    for _, frame in pairs(set.frames) do
        left = math.min(left, frame.x)
        top = math.min(top, frame.y)
        right = math.max(right, frame.x + frame.w)
        bottom = math.max(bottom, frame.y + frame.h)
    end
    local width, height = right - left, bottom - top
    for _, frame in pairs(set.frames) do
        frame.x = (frame.x - left) / width
        frame.y = (frame.y - top) / height
        frame.w = frame.w / width
        frame.h = frame.h / height
    end
end

local function retain_members(set, present)
    local old_count = #set.members
    for index = #set.members, 1, -1 do
        local id = set.members[index]
        if present[id] then
            present[id] = nil
        else
            remove_member(set, index)
        end
    end
    if #set.members > 0 then
        if #set.members ~= old_count then
            fit_remaining_frames(set)
        end
        return set
    end
end

function model.new()
    return { stage = nil, cards = {} }
end

local function surviving_sets(state, ids)
    local present = {}
    for _, id in ipairs(ids) do
        present[id] = true
    end
    local stage = state.stage and retain_members(state.stage, present)
    local cards = {}
    for _, card in ipairs(state.cards) do
        local surviving = retain_members(card, present)
        if surviving then cards[#cards + 1] = surviving end
    end
    return stage, cards, present
end

function model.reconcile(state, ids, focused_id)
    local stage, cards, present = surviving_sets(state, ids)
    if state.stage == nil then
        local id = ids[1]
        if focused_id ~= nil and present[focused_id] then
            id = focused_id
        end
        if id ~= nil then
            stage = singleton(id)
            present[id] = nil
        end
        for _, id in ipairs(ids) do
            if present[id] then
                cards[#cards + 1] = singleton(id)
                present[id] = nil
            end
        end
        state.stage = stage
        state.cards = cards
        return
    end

    for _, id in ipairs(ids) do
        if present[id] then
            if stage ~= nil then
                table.insert(cards, 1, stage)
            end
            stage = singleton(id)
            present[id] = nil
        end
    end

    if stage == nil then
        stage = table.remove(cards, 1)
    end

    state.stage = stage
    state.cards = cards
end

function model.promote(state, id)
    local index = card_index(state, id)
    if not index then
        return false
    end
    local card = state.cards[index]
    state.cards[index] = state.stage
    card.focus = id
    state.stage = card
    return true
end

function model.is_stage(state, id)
    return member_index(state.stage, id) ~= nil
end

function model.is_card(state, id)
    return card_index(state, id) ~= nil
end

function model.focus_stage(state, id)
    if not model.is_stage(state, id) then
        return false
    end
    state.stage.focus = id
    return true
end

local full_frame = { x = 0, y = 0, w = 1, h = 1 }

local function place_frame(frame, area)
    return {
        x = area.x + frame.x * area.w,
        y = area.y + frame.y * area.h,
        w = frame.w * area.w,
        h = frame.h * area.h,
    }
end

function model.placements(set, area)
    local placements = {}
    if not set then
        return placements
    end
    for _, id in ipairs(set.members) do
        local frame = set.frames and set.frames[id]
        placements[id] = place_frame(frame or full_frame, area)
    end
    return placements
end

local function join_panes(stage, card, stage_area)
    local fraction = #stage.members / (#stage.members + #card.members)
    if stage_area and stage_area.h > stage_area.w then
        return { x = 0, y = 0, w = 1, h = fraction }, { x = 0, y = fraction, w = 1, h = 1 - fraction }
    end
    return { x = 0, y = 0, w = fraction, h = 1 }, { x = fraction, y = 0, w = 1 - fraction, h = 1 }
end

function model.join(state, id, stage_area)
    local index = card_index(state, id)
    if not index then
        return false
    end
    local stage = state.stage
    local card = table.remove(state.cards, index)
    local stage_area_fraction, card_area_fraction = join_panes(stage, card, stage_area)
    local frames = model.placements(stage, stage_area_fraction)
    local added = model.placements(card, card_area_fraction)
    for _, member in ipairs(card.members) do
        stage.members[#stage.members + 1] = member
        frames[member] = added[member]
    end
    stage.frames = frames
    stage.focus = id
    return true
end

function model.toggle_split(state)
    local frames = state.stage and state.stage.frames
    if not frames then return false end
    for _, frame in pairs(frames) do
        frame.x, frame.y = frame.y, frame.x
        frame.w, frame.h = frame.h, frame.w
    end
    return true
end

function model.split(state, id)
    local index = card_index(state, id)
    if not index or #state.cards[index].members == 1 then
        return false
    end
    local card = table.remove(state.cards, index)
    for offset, member in ipairs(card.members) do
        table.insert(state.cards, index + offset - 1, singleton(member))
    end
    return true
end

function model.shelve(state, id, slot)
    local index = member_index(state.stage, id)
    if not index then
        return false
    end
    if #state.stage.members == 1 then
        if not state.cards[1] then
            return false
        end
        return model.promote(state, state.cards[1].focus)
    end
    remove_member(state.stage, index)
    fit_remaining_frames(state.stage)
    slot = math.max(1, math.min(slot or 1, #state.cards + 1))
    table.insert(state.cards, slot, singleton(id))
    return true
end

function model.reorder(state, id, slot)
    local index = card_index(state, id)
    if not index then
        return false
    end
    slot = math.max(1, math.min(slot, #state.cards))
    if index == slot then
        return false
    end
    local card = table.remove(state.cards, index)
    table.insert(state.cards, slot, card)
    return true
end

local function resize_boundary(frames, id, origin, size, cross_origin, cross_size, side, delta, length)
    if delta == 0 or length <= 0 or (side ~= -1 and side ~= 1) then
        return false
    end
    local target = frames[id]
    local boundary = target[origin]
    if side == 1 then
        boundary = boundary + target[size]
    end
    local tolerance = 1e-9
    if boundary <= tolerance or boundary >= 1 - tolerance then
        return false
    end

    local candidates = {}
    for _, frame in pairs(frames) do
        if math.abs(frame[origin] - boundary) <= tolerance then
            candidates[#candidates + 1] = { frame = frame, side = -1 }
        elseif math.abs(frame[origin] + frame[size] - boundary) <= tolerance then
            candidates[#candidates + 1] = { frame = frame, side = 1 }
        end
    end

    local first = target[cross_origin]
    local last = first + target[cross_size]
    local moving = {}
    -- Follow intersecting edges across junctions without resizing disconnected seams.
    local expanded = true
    while expanded do
        expanded = false
        for _, candidate in ipairs(candidates) do
            local start = candidate.frame[cross_origin]
            local finish = start + candidate.frame[cross_size]
            if not moving[candidate.frame] and start < last - tolerance and finish > first + tolerance then
                moving[candidate.frame] = candidate.side
                expanded = expanded or start < first or finish > last
                first = math.min(first, start)
                last = math.max(last, finish)
            end
        end
    end

    local min_delta, max_delta = -math.huge, math.huge
    local min_size = 32 / length
    for frame, direction in pairs(moving) do
        local room = math.max(0, frame[size] - min_size)
        if direction == 1 then
            min_delta = math.max(min_delta, -room)
        else
            max_delta = math.min(max_delta, room)
        end
    end
    if min_delta == -math.huge or max_delta == math.huge then
        return false
    end

    for frame, direction in pairs(moving) do
        local start = frame[cross_origin]
        local finish = start + frame[cross_size]
        for _, other in pairs(frames) do
            if not moving[other] and other[cross_origin] < finish - tolerance
                and other[cross_origin] + other[cross_size] > start + tolerance then
                local other_start = other[origin]
                local other_end = other_start + other[size]
                if direction == 1 and other_start >= boundary then
                    max_delta = math.min(max_delta, other_start - boundary)
                elseif direction == -1 and other_end <= boundary then
                    min_delta = math.max(min_delta, other_end - boundary)
                end
            end
        end
    end

    local adjustment = math.min(max_delta, math.max(min_delta, delta / length))
    if math.abs(adjustment) <= tolerance then
        return false
    end
    for frame, direction in pairs(moving) do
        if direction == -1 then
            frame[origin] = frame[origin] + adjustment
        end
        frame[size] = frame[size] + direction * adjustment
    end
    return true
end

function model.resize_stage(state, id, area, dx, dy, edge_x, edge_y)
    if not model.is_stage(state, id) or not state.stage.frames then
        return false
    end
    local frames = state.stage.frames
    local resized_x = resize_boundary(frames, id, "x", "w", "y", "h", edge_x, dx, area.w)
    local resized_y = resize_boundary(frames, id, "y", "h", "x", "w", edge_y, dy, area.h)
    return resized_x or resized_y
end

local function horizontal_strip(edge)
    return edge == "top" or edge == "bottom"
end

function model.strip_thickness(area, edge, size)
    local length = horizontal_strip(edge) and area.h or area.w
    if not size then return math.min(length / 5, 240) end
    return math.min(length * 0.45, math.max(64, size))
end

local function split_area(area, edge, thickness)
    local stage = { x = area.x, y = area.y, w = area.w, h = area.h }
    local strip = { x = area.x, y = area.y, w = area.w, h = area.h }
    if horizontal_strip(edge) then
        stage.h = area.h - thickness
        strip.h = thickness
        if edge == "bottom" then
            strip.y = area.y + stage.h
        else
            stage.y = area.y + thickness
        end
    else
        stage.w = area.w - thickness
        strip.w = thickness
        if edge == "right" then
            strip.x = area.x + stage.w
        else
            stage.x = area.x + thickness
        end
    end
    return stage, strip
end

function model.collapsed_handle(area, edge)
    local length = horizontal_strip(edge) and area.h or area.w
    local _, handle = split_area(area, edge, math.min(6, length))
    return handle
end

function model.drop_target(state, id, x, y, area, stage_area, slots, edge, strip_options)
    if x < area.x or y < area.y or x >= area.x + area.w or y >= area.y + area.h then
        return
    end
    local card = card_index(state, id)
    if strip_options and strip_options.collapse and #state.cards == 0 and state.stage and #state.stage.members > 1 then
        stage_area = split_area(area, edge, model.strip_thickness(area, edge, strip_options.size))
    end
    if x >= stage_area.x and x < stage_area.x + stage_area.w
        and y >= stage_area.y and y < stage_area.y + stage_area.h then
        if card then
            return { action = "join", source = card }
        end
        return
    end

    local destination = 1
    local horizontal = horizontal_strip(edge)
    local position = horizontal and x or y
    for index, rect in ipairs(slots) do
        local midpoint = horizontal and rect.x + rect.w / 2 or rect.y + rect.h / 2
        if position < midpoint then break end
        if index ~= card then
            destination = destination + 1
        end
    end
    if card then
        if card ~= destination then
            return { action = "reorder", source = card, slot = destination }
        end
    elseif model.is_stage(state, id) then
        if #state.stage.members > 1 then
            return { action = "shelve", slot = destination }
        elseif #state.cards > 0 then
            return { action = "shelve", slot = 1 }
        end
    end
end

local function apply_drop(state, id, stage_area, plan)
    if plan.action == "join" then
        return model.join(state, id, stage_area)
    elseif plan.action == "reorder" then
        return model.reorder(state, id, plan.slot)
    else
        return model.shelve(state, id, plan.slot)
    end
end

function model.drop(state, id, x, y, area, stage_area, slots, edge, strip_options)
    local plan = model.drop_target(state, id, x, y, area, stage_area, slots, edge, strip_options)
    return plan ~= nil and apply_drop(state, id, stage_area, plan)
end

local function copy_set(set)
    local result = { members = { table.unpack(set.members) }, focus = set.focus }
    if set.frames then
        result.frames = {}
        for id, frame in pairs(set.frames) do
            result.frames[id] = { x = frame.x, y = frame.y, w = frame.w, h = frame.h }
        end
    end
    return result
end

function model.record(state, operation, ...)
    local previous = model.new()
    previous.stage = state.stage and copy_set(state.stage)
    for index, card in ipairs(state.cards) do
        previous.cards[index] = copy_set(card)
    end
    if not operation(state, ...) then return false end
    state.previous = previous
    return true
end

function model.undo(state, ids)
    local previous = state.previous
    if not previous then return false end
    state.previous = nil

    local stage, cards, present = surviving_sets(previous, ids)
    stage = stage or table.remove(cards, 1)
    if not stage then return false end
    for _, id in ipairs(ids) do
        if present[id] then cards[#cards + 1] = singleton(id) end
    end
    state.stage = stage
    state.cards = cards
    return true
end

function model.project_drop(state, id, area, stage_area, slots, plan, edge, native, strip_options)
    local projected = { stage = state.stage, cards = { table.unpack(state.cards) } }
    if plan.action == "shelve" and #state.stage.members == 1 then
        projected.cards[1] = copy_set(state.cards[1])
    elseif plan.action ~= "reorder" then
        projected.stage = copy_set(state.stage)
    end
    apply_drop(projected, id, stage_area, plan)

    local label_rows = native and model.label_rows(projected) or 0
    local stage, cards = model.geometry(area, #projected.cards, edge, label_rows, strip_options)
    local vacancy, target
    if plan.source then
        vacancy = slots[plan.source]
    else
        vacancy = model.placements(state.stage, stage_area)[id]
    end
    if plan.action == "join" then
        local _, pane = join_panes(state.stage, state.cards[plan.source], stage)
        target = place_frame(pane, stage)
    else
        target = cards[plan.slot]
    end
    return projected, stage, cards, target, vacancy
end

function model.label_rows(state)
    for _, card in ipairs(state.cards) do
        if #card.members > 1 then
            return 3
        end
    end
    return #state.cards > 0 and 2 or 0
end

function model.geometry(area, card_count, edge, label_rows, strip_options)
    local horizontal = horizontal_strip(edge)
    local thickness = model.strip_thickness(area, edge, strip_options and strip_options.size)
    if card_count == 0 and strip_options and strip_options.collapse then thickness = 0 end
    local stage, strip = split_area(area, edge, thickness)
    local cards = {}
    if card_count == 0 then
        return stage, cards, strip
    end

    local rows = label_rows or 0
    local label_height = rows > 0 and rows * 16 + 8 or 0
    local length = horizontal and area.w or area.h
    local preferred = horizontal and thickness * 4 / 3 or thickness * 3 / 4 + label_height
    local extent = math.min(preferred, length / card_count)
    local card_height = horizontal and thickness or extent
    rows = math.min(rows, math.max(0, math.floor((card_height - 9) / 16)))
    label_height = rows > 0 and rows * 16 + 8 or 0
    local start = (length - card_count * extent) / 2
    for index = 1, card_count do
        local offset = start + (index - 1) * extent
        local card = {
            x = strip.x + (horizontal and offset or 0),
            y = strip.y + (horizontal and 0 or offset),
            w = horizontal and extent or thickness,
            h = card_height,
        }
        card.thumbnail = { x = card.x, y = card.y, w = card.w, h = card.h - label_height }
        card.label = { x = card.x, y = card.y + card.thumbnail.h, w = card.w, h = label_height, rows = rows }
        cards[index] = card
    end
    return stage, cards, strip
end

return model

#include "overview.hpp"
#include "shelf.hpp"
#include <linux/input-event-codes.h>
#include <hyprland/src/input/Keys.hpp>
#include <hyprland/src/event/EventBus.hpp>
#include <hyprland/src/keybinds/Manager.hpp>
#include <hyprland/src/managers/SeatManager.hpp>
#include <hyprland/src/managers/SessionLockManager.hpp>
#include <hyprland/src/managers/input/InputManager.hpp>
#include <hyprland/src/output/Monitor.hpp>
#include <hyprland/src/pointer/PointerManager.hpp>
#include <hyprland/src/pointer/cursor/CursorShapeOverrideController.hpp>
#include <hyprland/src/render/Context.hpp>
#include <hyprland/src/render/Renderer.hpp>
#include <xkbcommon/xkbcommon-keysyms.h>
#include <unordered_map>

namespace Overview {
namespace {
struct Press {
    Target target;
    Vector2D origin;
    bool dragging = false;
};

PHLMONITORREF output;
std::optional<Press> press;
// A binding can dismiss the overview before the matching release.
std::unordered_map<uint32_t, WP<IPointer>> heldButtons;
std::vector<Tile> lastTiles;
Target hover;

void captureKeyboard(bool active) {
    // The seat dispatches unclaimed keys here after Hyprland has resolved its bindings.
    struct Sink final : IKeyboardEventHandler {
        void onKeyboardKey(const IKeyboard::SKeyEvent&, SP<IKeyboard>) override {}
    };
    static const SP<IKeyboardEventHandler> sink = makeShared<Sink>();
    auto& handlers = g_pSeatManager->m_keyboardEventHandlers;
    if (active)
        handlers.push(sink);
    else
        handlers.remove(sink);
}

Target hit(std::span<const Tile> tiles, Vector2D pointer, bool movingWindow = false) {
    for (const auto& tile : tiles) {
        if (!tile.box.containsPoint(pointer))
            continue;
        const auto [kind, id] = tile.target;
        if (!movingWindow && !tile.close.empty() && tile.close.containsPoint(pointer))
            return {kind == Kind::Window ? Kind::Close : Kind::Remove, id};
        if (!tile.pin.empty() && tile.pin.containsPoint(pointer))
            return {Kind::Pin, id};
        return tile.target;
    }
    return {};
}

Target dropSlot(const Frame& frame) {
    const auto spaces = frame.spaceTiles();
    const auto source = std::ranges::find(spaces, frame.drag, &Tile::target);
    if (source == spaces.end())
        return {};
    const auto x = source->box.middle().x + frame.pointer.x - frame.origin.x;
    return std::ranges::min_element(spaces, {}, [&](const Tile& tile) {
        return std::abs(tile.box.middle().x - x);
    })->target;
}

Frame current(const PHLMONITOR& monitor) {
    Frame frame{.scene = snapshot(monitor), .pointer = g_pInputManager->getMouseCoordsInternal() - monitor->m_position};
    if (press && press->dragging) {
        frame.drag = press->target;
        frame.origin = press->origin;
    }
    layout(frame, monitor->m_size);
    frame.hover = frame.drag.kind == Kind::Space ? dropSlot(frame) : hit(frame.tiles, frame.pointer, frame.drag.kind == Kind::Window);
    return frame;
}
}

bool visible() {
    return !output.expired();
}

void invalidate() {
    if (const auto monitor = output.lock())
        g_pHyprRenderer->damageMonitor(monitor);
}

void open(PHLMONITOR monitor) {
    // Keep fullscreen surfaces in the compositor while the overlay is visible.
    Pointer::mgr()->lockSoftwareForMonitor(monitor);
    Pointer::Cursor::overrideController->setOverride("left_ptr", Pointer::Cursor::CURSOR_OVERRIDE_DND);
    output = monitor;
    captureKeyboard(true);
    press.reset();
    hover = {};
    invalidate();
}

void dismiss() {
    if (!visible())
        return;
    captureKeyboard(false);
    Pointer::Cursor::overrideController->unsetOverride(Pointer::Cursor::CURSOR_OVERRIDE_DND);
    Pointer::mgr()->unlockSoftwareForMonitor(output.lock());
    invalidate();
    output.reset();
    lastTiles.clear();
    press.reset();
}

void forget(const PHLWINDOW& window) {
    if (press && press->target.id == Shelf::addressOf(window.get()))
        press.reset();
    invalidate();
}

void render(const Event::SRenderStageEvent& event) {
    if (event.stage != RENDER_LAST_MOMENT || !event.context || event.monitor != output.lock())
        return;
    auto& context = event.context->get();
    if (context.m_mode != Render::RENDER_MODE_NORMAL || g_pSessionLockManager->isSessionLocked() ||
        event.monitor->m_dpmsBlackOpacity->value() != 0.F)
        return;
    auto frame = current(event.monitor);
    hover = frame.hover;
    draw(event, frame);
    lastTiles = std::move(frame.tiles);
    // Hyprland queues the software cursor before the final render stage.
    if (g_pHyprRenderer->shouldRenderCursor())
        Pointer::mgr()->renderSoftwareCursorsFor(context, event.monitor, Time::steadyNow(), context.m_data.damage);
}

void damageWindow(const PHLWINDOW& window) {
    const auto monitor = output.lock();
    if (!monitor)
        return;
    const Target target{Kind::Window, Shelf::addressOf(window.get())};
    const auto tile = std::ranges::find(lastTiles, target, &Tile::target);
    if (tile == lastTiles.end())
        return;
    if (press && press->dragging && press->target == target)
        return invalidate();
    g_pHyprRenderer->damageBox(tile->cell.copy().translate(monitor->m_position));
}

void motion(Vector2D position) {
    const auto monitor = output.lock();
    if (!monitor)
        return;
    const auto pointer = position - monitor->m_position;
    if (press) {
        const auto delta = pointer - press->origin;
        if ((press->target.kind == Kind::Space && std::abs(delta.x) >= 6) ||
            (press->target.kind == Kind::Window && std::hypot(delta.x, delta.y) >= 6))
            press->dragging = true;
        if (press->dragging)
            return invalidate();
    }
    const auto next = hit(lastTiles, pointer);
    if (next == hover)
        return;
    for (const auto& tile : lastTiles) {
        if (tile.target.id == hover.id || tile.target.id == next.id)
            g_pHyprRenderer->damageBox(tile.box.copy().translate(monitor->m_position).expand(3));
    }
    hover = next;
}

static void button(bool down) {
    const auto monitor = output.lock();
    if (!monitor || (!down && !press))
        return;
    const auto frame = current(monitor);
    const auto target = frame.hover;
    if (down) {
        press = Press{target, frame.pointer};
        return;
    }

    const auto start = press->target;
    press.reset();
    invalidate();
    if (frame.drag.kind == Kind::Window) {
        if (target.kind == Kind::Space || target.kind == Kind::Aux || target.kind == Kind::Add)
            relocate(monitor, frame.scene.window(start.id), target);
    } else if (frame.drag.kind == Kind::Space) {
        if (target.kind == Kind::Space)
            reorder(monitor, start.id, target.id);
    } else if (start == target) {
        if (target.kind == Kind::Background || target.kind == Kind::Window) {
            dismiss();
            g_pInputManager->refocusPointer();
        }
        if (target.kind != Kind::Background)
            activate(monitor, target, frame.scene);
    }
}

bool routeButton(const IPointer::SButtonEvent& event, unsigned modifiers) {
    if (event.state == WL_POINTER_BUTTON_STATE_PRESSED) {
        if (!visible())
            return false;
        auto& pointer = heldButtons[event.button];
        if (event.button == BTN_LEFT && modifiers == 0)
            button(true);
        else if (!press) {
            pointer = g_pSeatManager->m_mouse;
            if (const auto mouse = pointer.lock())
                Keybinds::mgr()->onMouseEvent(event, mouse);
        }
    } else {
        const auto held = heldButtons.extract(event.button);
        if (held.empty())
            return false;
        if (const auto mouse = held.mapped().lock())
            Keybinds::mgr()->onMouseEvent(event, mouse);
        else if (event.button == BTN_LEFT)
            button(false);
    }
    return true;
}

bool routeAxis(const IPointer::SAxisEvent& event) {
    if (!visible())
        return false;
    const auto mouse = g_pSeatManager->m_mouse.lock();
    if (mouse && !press)
        Keybinds::mgr()->onAxisEvent(event, mouse);
    return true;
}

bool key(uint32_t symbol, unsigned modifiers) {
    const auto monitor = output.lock();
    if (!monitor)
        return false;
    if (symbol >= XKB_KEY_KP_0 && symbol <= XKB_KEY_KP_9)
        symbol = XKB_KEY_0 + symbol - XKB_KEY_KP_0;
    const bool move = (symbol == XKB_KEY_Left || symbol == XKB_KEY_Right) &&
        modifiers == static_cast<unsigned>(Input::HL_MODIFIER_CTRL | Input::HL_MODIFIER_SHIFT);
    const bool pin = symbol == XKB_KEY_p || symbol == XKB_KEY_P;
    const bool digit = symbol >= XKB_KEY_0 && symbol <= XKB_KEY_9;
    if (!move && (modifiers || (!digit && !pin && symbol != XKB_KEY_Escape)))
        return false;

    if (symbol == XKB_KEY_Escape) {
        if (press) {
            press.reset();
            invalidate();
        } else
            dismiss();
        return true;
    }
    if (press)
        return true;
    if (pin) {
        const auto frame = current(monitor);
        if (frame.hover.kind == Kind::Window || frame.hover.kind == Kind::Pin || frame.hover.kind == Kind::Close) {
            activate(monitor, {Kind::Pin, frame.hover.id}, frame.scene);
            invalidate();
        }
        return true;
    }

    const auto scene = snapshot(monitor);
    const auto& spaces = scene.spaces;
    if (move) {
        const auto it = std::ranges::find(spaces, scene.active, &Space::id);
        if (scene.aux || it == spaces.end())
            return true;
        const auto index = it - spaces.begin() + (symbol == XKB_KEY_Left ? -1 : 1);
        if (index < 0 || index >= std::ssize(spaces))
            return true;
        reorder(monitor, it->id, spaces[index].id);
    } else if (symbol == XKB_KEY_0) {
        activate(monitor, {Kind::Aux}, scene);
    } else {
        const auto index = symbol - XKB_KEY_1;
        if (index >= spaces.size())
            return true;
        activate(monitor, {Kind::Space, spaces[index].id}, scene);
    }
    invalidate();
    return true;
}
}

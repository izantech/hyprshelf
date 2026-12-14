#include <hyprland/src/plugins/PluginAPI.hpp>
#include <hyprland/src/config/shared/actions/ConfigActions.hpp>
#include <hyprland/src/config/shared/workspace/WorkspaceRuleManager.hpp>
#include <hyprland/src/desktop/state/FocusState.hpp>
#include <hyprland/src/desktop/state/WindowState.hpp>
#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/output/Monitor.hpp>
#include <hyprland/src/state/WorkspaceState.hpp>
#include <hyprland/src/state/workspace/Resolver.hpp>
#include <hyprland/src/workspace/query/Query.hpp>

#include "overview.hpp"
#include "shelf.hpp"

namespace Overview {
namespace {
struct Slot {
    uintptr_t id;
    std::string selector;
    std::string name;
    PHLWORKSPACEREF workspace;
};

struct Bar {
    PHLMONITORREF monitor;
    std::vector<Slot> slots;
    std::vector<PHLWORKSPACEREF> removed;
};

std::unordered_map<std::string, Bar> bars;
uintptr_t nextID = 1;

PHLWORKSPACE lookup(const std::string& selector) {
    return State::workspaceState()->query().input(selector).run();
}

std::string auxiliary(PHLMONITOR monitor) {
    if (monitor->m_activeSpecialWorkspace)
        return monitor->m_activeSpecialWorkspace->addressableName();
    const std::string base = "special:hyprshelf";
    const auto local = base + "-" + monitor->m_name;
    const auto shared = lookup(base);
    return lookup(local) || (shared && shared->m_monitor != monitor) ? local : base;
}

Bar& sync(PHLMONITOR monitor) {
    std::erase_if(bars, [](const auto& pair) { return !pair.second.monitor; });
    auto& bar = bars[monitor->m_name];
    bar.monitor = monitor;
    std::erase_if(bar.removed, [](const auto& workspace) {
        return !workspace || workspace->visible() || workspace->getWindowCount() != 0;
    });

    std::erase_if(bar.slots, [](const Slot& slot) { return slot.workspace && Workspace::selector(*slot.workspace) != slot.selector; });
    const bool initial = bar.slots.empty();
    for (const auto& workspace : State::workspaceState()->workspaces()) {
        if (workspace->type() != Workspace::eWorkspaceType::NORMAL || std::ranges::contains(bar.removed, workspace))
            continue;
        const auto selector = Workspace::selector(*workspace);
        const auto slot = std::ranges::find(bar.slots, selector, &Slot::selector);
        if (workspace->m_monitor != monitor) {
            if (slot != bar.slots.end())
                bar.slots.erase(slot);
        } else if (slot == bar.slots.end())
            bar.slots.push_back({nextID++, selector, workspace->displayName(), workspace});
        else {
            slot->name = workspace->displayName();
            slot->workspace = workspace;
        }
    }
    if (initial)
        std::ranges::stable_sort(bar.slots, {}, [](const Slot& slot) { return slot.workspace->numberedID().value_or(UINT32_MAX); });
    return bar;
}

PHLWORKSPACE destination(PHLMONITOR monitor, const Bar& bar, Target target, bool empty) {
    const auto& slots = bar.slots;
    if (target.kind == Kind::Add && canAddSpace(slots.size())) {
        for (uint32_t number = 1; number; ++number) {
            const auto selector = std::to_string(number);
            const auto bound = Config::workspaceRuleMgr()->getBoundMonitorForWS(selector);
            if ((bound && bound != monitor) || lookup(selector))
                continue;
            const auto reserved = [&](const auto& pair) { return std::ranges::contains(pair.second.slots, selector, &Slot::selector); };
            if (!std::ranges::any_of(bars, reserved))
                return State::workspaceState()->createNumbered(Workspace::SWorkspaceNumberedID{number}, monitor, {}, empty);
        }
    }
    if (target.kind == Kind::Aux) {
        const auto selector = auxiliary(monitor);
        if (const auto workspace = lookup(selector))
            return workspace;
        return State::workspaceState()->createSpecial(selector, monitor, empty);
    }
    if (target.kind != Kind::Space)
        return nullptr;
    const auto slot = std::ranges::find(slots, target.id, &Slot::id);
    if (slot == slots.end())
        return nullptr;
    if (const auto workspace = slot->workspace.lock())
        return workspace;
    auto address = State::Workspace::resolver()->getWorkspaceTargetFromString(slot->selector, monitor);
    address.displayName = slot->name;
    return State::workspaceState()->create(address, monitor, empty);
}

void show(PHLMONITOR monitor, PHLWORKSPACE workspace) {
    if (workspace->type() == Workspace::eWorkspaceType::NORMAL)
        monitor->setSpecialWorkspace(nullptr);
    monitor->changeWorkspace(workspace, false, true);
}

void remove(PHLMONITOR monitor, uintptr_t id) {
    auto& bar = sync(monitor);
    const auto slot = std::ranges::find(bar.slots, id, &Slot::id);
    if (slot == bar.slots.end() || bar.slots.size() < 2)
        return;
    const auto source = slot->workspace.lock();
    if (source) {
        const auto neighbor = slot == bar.slots.begin() ? slot + 1 : slot - 1;
        const auto dest = destination(monitor, bar, {Kind::Space, neighbor->id}, source->getWindowCount() == 0);
        if (!dest || dest->m_monitor != monitor)
            return;
        const auto windows = Desktop::windowState()->windows();
        for (const auto& window : windows) {
            if (window->mapped() && window->m_workspace == source && !window->isHidden())
                (void)Config::Actions::moveToWorkspace(dest, true, window);
        }
        if (monitor->m_activeWorkspace == source)
            monitor->changeWorkspace(dest, false, true);
        dest->ready();
        bar.removed.emplace_back(source);
    }
    std::erase_if(bar.slots, [&](const Slot& item) { return item.id == id; });
}
}

PHLWINDOW Scene::window(uintptr_t address) const {
    for (const auto& window : windows) {
        if (Shelf::addressOf(window.get()) == address)
            return window;
    }
    return nullptr;
}

Scene snapshot(PHLMONITOR monitor) {
    Scene scene;
    const auto current = monitor->getCurrentWorkspace();
    if (!current || !monitor->m_activeWorkspace)
        return scene;
    const auto& bar = sync(monitor);
    const auto aux = lookup(auxiliary(monitor));
    scene.aux = !!monitor->m_activeSpecialWorkspace;
    scene.shelf = Shelf::enabled(current);

    std::unordered_map<const Workspace::CHLWorkspace*, int> counts;
    int pinned = 0;
    for (const auto& window : Desktop::windowState()->windows()) {
        if (!window->mapped() || window->isHidden() || !window->m_workspace || window->m_monitor != monitor)
            continue;
        const bool pin = static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED);
        if (pin)
            ++pinned;
        else
            ++counts[window->m_workspace.get()];
        if (pin || window->m_workspace == current)
            scene.windows.push_back(window);
    }
    std::ranges::sort(scene.windows, {}, [](const auto& window) { return window->metadata().stableID(); });
    scene.auxCount = counts[aux.get()] + pinned;
    for (const auto& slot : bar.slots) {
        if (slot.workspace == monitor->m_activeWorkspace)
            scene.active = slot.id;
        scene.spaces.push_back({slot.id, slot.name, counts[slot.workspace.lock().get()] + pinned});
    }
    return scene;
}

void activate(PHLMONITOR monitor, Target target, const Scene& scene) {
    if (target.kind == Kind::Shelf)
        return toggleShelf(monitor);
    if (target.kind == Kind::Remove)
        return remove(monitor, target.id);
    if (target.kind == Kind::Window || target.kind == Kind::Close || target.kind == Kind::Pin) {
        const auto window = scene.window(target.id);
        if (!window)
            return;
        if (target.kind == Kind::Window)
            Desktop::focusState()->fullWindowFocus(window, Desktop::FOCUS_REASON_CLICK);
        else if (target.kind == Kind::Close)
            (void)Config::Actions::closeWindow(window);
        else
            (void)Config::Actions::pinWindow(Config::Actions::TOGGLE_ACTION_TOGGLE, window);
        return;
    }
    if (target.kind == Kind::Aux && monitor->m_activeSpecialWorkspace) {
        monitor->setSpecialWorkspace(nullptr);
        return;
    }
    if (const auto workspace = destination(monitor, sync(monitor), target, true)) {
        if (workspace->m_monitor == monitor)
            show(monitor, workspace);
        workspace->ready();
    }
}

void relocate(PHLMONITOR monitor, PHLWINDOW window, Target target) {
    if (!window || (window->m_state & Desktop::View::WINDOW_STATE_PINNED))
        return;
    if (const auto workspace = destination(monitor, sync(monitor), target, false)) {
        if (workspace->m_monitor == monitor)
            (void)Config::Actions::moveToWorkspace(workspace, true, window);
        workspace->ready();
    }
}

void reorder(PHLMONITOR monitor, uintptr_t source, uintptr_t destination) {
    auto& slots = sync(monitor).slots;
    const auto from = std::ranges::find(slots, source, &Slot::id);
    const auto to = std::ranges::find(slots, destination, &Slot::id);
    if (from == slots.end() || to == slots.end())
        return;
    if (from < to)
        std::rotate(from, from + 1, to + 1);
    else if (from > to)
        std::rotate(to, from, from + 1);
}
}

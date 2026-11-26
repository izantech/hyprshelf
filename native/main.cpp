// Adapted from Omarchy Stage's thumbnail renderer. See THIRD_PARTY_NOTICES.md.
#include <hyprland/src/plugins/PluginAPI.hpp>
#include <hyprland/src/desktop/state/FocusState.hpp>
#include <hyprland/src/desktop/state/ViewState.hpp>
#include <hyprland/src/desktop/view/Popup.hpp>
#include <hyprland/src/desktop/view/WLSurface.hpp>
#include <hyprland/src/desktop/view/window/WaylandBackend.hpp>
#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/event/EventBus.hpp>
#include <hyprland/src/layout/algorithm/Algorithm.hpp>
#include <hyprland/src/layout/space/Space.hpp>
#include <hyprland/src/layout/supplementary/WorkspaceAlgoMatcher.hpp>
#include <hyprland/src/managers/SeatManager.hpp>
#include <hyprland/src/managers/SessionLockManager.hpp>
#include <hyprland/src/managers/eventLoop/EventLoopManager.hpp>
#include <hyprland/src/managers/fullscreen/FullscreenController.hpp>
#include <hyprland/src/managers/input/InputManager.hpp>
#include <hyprland/src/output/Monitor.hpp>
#include <hyprland/src/protocols/InputCapture.hpp>
#include <hyprland/src/protocols/core/Compositor.hpp>
#include <hyprland/src/render/Context.hpp>
#include <hyprland/src/render/ElementRenderer.hpp>
#include <hyprland/src/render/Renderer.hpp>
#include <hyprland/src/render/pass/SurfacePassElement.hpp>
#include <hyprland/src/workspace/HLWorkspace.hpp>

#include <lua.hpp>
#include <linux/input-event-codes.h>

#include <array>
#include <charconv>
#include <format>

namespace {
using Desktop::View::CWaylandBackend;
using Desktop::View::CWindow;
using Desktop::View::CWLSurface;
using Desktop::View::IGeometric;

constexpr std::string_view revision = "11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947";
constexpr double dragThreshold = 8;

struct Role {
    PHLWINDOWREF window;
    std::optional<Vector2D> previewSize;
    bool card;
    bool grouped;
};

struct Gesture {
    uintptr_t address;
    Vector2D origin;
    uint32_t button;
    bool moved = false;
};

struct PointerReport {
    uintptr_t address;
    bool pressed;
    Vector2D position;
    unsigned modifiers;
    bool moved;
    uint32_t button;
};

HANDLE handle = nullptr;
std::unordered_map<uintptr_t, Role> roles;
std::unordered_map<const CWaylandBackend*, uintptr_t> previews;
std::optional<Gesture> gesture;
std::vector<PointerReport> reports;
UP<SEventLoopDoLaterLock> reportPending;
UP<SEventLoopDoLaterLock> configurePending;
std::unordered_map<uintptr_t, PHLWINDOWREF> pendingSizes;
CHyprSignalListener buttons, motion, closeWindow;

CFunctionHook* configureHook = nullptr;
CFunctionHook* uvHook = nullptr;
CFunctionHook* boxHook = nullptr;
CFunctionHook* visibilityHook = nullptr;
CFunctionHook* damageHook = nullptr;
CFunctionHook* pointerFocusHook = nullptr;
CFunctionHook* pointerMotionHook = nullptr;

uintptr_t addressOf(const CWindow* window) {
    return reinterpret_cast<uintptr_t>(window);
}

const Role* getRole(const CWindow* window) {
    if (!window)
        return nullptr;

    const auto role = roles.find(addressOf(window));
    if (role == roles.end() || role->second.window.lock().get() != window)
        return nullptr;

    if (!window->mapped() || window->isFloating() || window->isHidden() || !window->m_workspace ||
        window->backend().parent() || Fullscreen::controller()->hasFullscreen(window->m_workspace))
        return nullptr;

    const auto space = window->m_workspace->space();
    if (!space || !space->algorithm() ||
        Layout::Supplementary::algoMatcher()->getNameForTiledAlgo(space->algorithm()->tiledAlgo().get()) != "lua:hyprshelf")
        return nullptr;

    return &role->second;
}

std::optional<Vector2D> previewSize(const CWindow* window) {
    const auto role = getRole(window);
    return role ? role->previewSize : std::nullopt;
}

Vector2D scaleFor(const CWindow* window, const Vector2D& fullSize) {
    return window->size(IGeometric::GEOMETRIC_CURRENT) / fullSize;
}

using Configure = void (*)(CWaylandBackend*, const CBox&, PHLMONITOR, bool);
// Optimized compositor calls can borrow storage for by-value shared pointers.
void configure(CWaylandBackend* backend, const CBox& logicalBox, PHLMONITOR monitor, bool force) {
    CBox box = logicalBox;
    if (const auto preview = previews.find(backend); preview != previews.end()) {
        if (const auto role = roles.find(preview->second); role != roles.end()) {
            if (const auto size = previewSize(role->second.window.lock().get())) {
                box.width = size->x;
                box.height = size->y;
            }
        }
    }
    reinterpret_cast<Configure>(configureHook->m_original)(backend, box, monitor, force);
}

using CalculateUV = void (*)(Render::IElementRenderer*, Render::CRenderContext&, PHLWINDOW, SP<CWLSurfaceResource>, PHLMONITOR, bool,
                             const Vector2D&, const Vector2D&, bool);
void calculateUV(Render::IElementRenderer* renderer, Render::CRenderContext& context, PHLWINDOW window, SP<CWLSurfaceResource> surface,
                 PHLMONITOR monitor, bool main, const Vector2D& projected, const Vector2D& logical, bool fixMisaligned) {
    if (!surface || !previewSize(window.get())) {
        reinterpret_cast<CalculateUV>(uvHook->m_original)(renderer, context, window, surface, monitor, main,
                                                         projected, logical, fixMisaligned);
        return;
    }

    auto& data = context.m_data;
    data.primarySurfaceUVTopLeft = {-1, -1};
    data.primarySurfaceUVBottomRight = {-1, -1};
    const auto& current = surface->m_current;
    if (!current.viewport.hasSource || current.bufferSize.x <= 0 || current.bufferSize.y <= 0)
        return;

    auto source = current.viewport.source;
    const auto buffer = current.bufferSize;
    const auto transformed = current.transform % 2 == 1 ? Vector2D{buffer.y, buffer.x} : buffer;
    source.scale(current.scale);
    source.transform(Math::wlTransformToHyprutils(Math::invertTransform(current.transform)), transformed.x, transformed.y);

    data.primarySurfaceUVTopLeft = source.pos() / buffer;
    data.primarySurfaceUVBottomRight = (source.pos() + source.size()) / buffer;
}

using GetTexBox = CBox (*)(CSurfacePassElement*);
CBox getTexBox(CSurfacePassElement* element) {
    const auto& data = element->m_data;
    const auto size = previewSize(data.pWindow.get());
    if (!size || !data.surface || !data.pMonitor || data.popup)
        return reinterpret_cast<GetTexBox>(boxHook->m_original)(element);

    const auto scale = scaleFor(data.pWindow.get(), *size);
    const auto surfacePos = data.localPos * scale;
    const auto surfaceSize = data.mainSurface ? Vector2D{data.w, data.h} : data.surface->m_current.size * scale;
    return CBox{data.pos - data.pMonitor->m_position + surfacePos, surfaceSize}.noNegativeSize();
}

using VisibleRegion = CRegion (*)(CSurfacePassElement*, Render::CRenderContext&, bool&);
CRegion visibleRegion(CSurfacePassElement* element, Render::CRenderContext& context, bool& cancel) {
    auto region = reinterpret_cast<VisibleRegion>(visibilityHook->m_original)(element, context, cancel);
    const auto& data = element->m_data;
    if (const auto size = previewSize(data.pWindow.get()); size && !data.popup && data.pMonitor) {
        const auto offset = data.localPos * (scaleFor(data.pWindow.get(), *size) - Vector2D{1, 1});
        region.translate(offset * data.pMonitor->m_scale);
    }
    return region;
}

PHLWINDOW cardOwner(const SP<CWLSurfaceResource>& surface) {
    if (!surface || roles.empty())
        return nullptr;

    const auto wl = CWLSurface::fromResource(surface);
    if (!wl || !wl->view())
        return nullptr;

    if (const auto window = CWindow::fromView(wl->view())) {
        const auto role = getRole(window.get());
        return role && role->card ? window : nullptr;
    }
    if (const auto popup = Desktop::View::CPopup::fromView(wl->view())) {
        const auto window = popup->windowOwner();
        const auto role = getRole(window.get());
        return role && role->card ? window : nullptr;
    }
    if (wl->view()->type() != Desktop::View::VIEW_TYPE_SUBSURFACE)
        return nullptr;

    for (const auto& [_, role] : roles) {
        const auto window = role.window.lock();
        if (!role.card || !getRole(window.get()))
            continue;
        const auto root = window->backend().surface();
        if (!root)
            continue;

        bool found = false;
        root->breadthfirst([&](SP<CWLSurfaceResource> child, const Vector2D&, void*) { found |= child == surface; }, nullptr);
        if (found)
            return window;
    }
    return nullptr;
}

using DamageSurface = void (*)(Render::IHyprRenderer*, SP<CWLSurfaceResource>, double, double, double);
void damageSurface(Render::IHyprRenderer* renderer, SP<CWLSurfaceResource> surface, double x, double y, double scale) {
    if (const auto window = cardOwner(surface); previewSize(window.get())) {
        renderer->damageWindow(window);
        return;
    }
    reinterpret_cast<DamageSurface>(damageHook->m_original)(renderer, surface, x, y, scale);
}

using SetPointerFocus = void (*)(CSeatManager*, SP<CWLSurfaceResource>, const Vector2D&);
void setPointerFocus(CSeatManager* seat, SP<CWLSurfaceResource> surface, const Vector2D& position) {
    reinterpret_cast<SetPointerFocus>(pointerFocusHook->m_original)(seat, cardOwner(surface) ? nullptr : surface, position);
}

using SendPointerMotion = void (*)(CSeatManager*, uint32_t, const Vector2D&);
void sendPointerMotion(CSeatManager* seat, uint32_t time, const Vector2D& position) {
    if (cardOwner(seat->m_state.pointerFocus.lock())) {
        seat->setPointerFocus(nullptr, {});
        return;
    }
    reinterpret_cast<SendPointerMotion>(pointerMotionHook->m_original)(seat, time, position);
}

void queueReport(PointerReport report) {
    reports.push_back(report);
    if (reportPending)
        return;

    reportPending = g_pEventLoopManager->doLaterLock([] {
        reportPending.reset();
        const auto batch = std::exchange(reports, {});
        for (const auto& entry : batch) {
            HyprlandAPI::invokeHyprctlCommand("eval", std::format(
                "local s = package.loaded.hyprshelf; if type(s) == 'table' and s.pointer_button then "
                "s.pointer_button('0x{:x}', {}, {}, {}, {}, {}, {}) end",
                entry.address, entry.pressed, entry.position.x, entry.position.y, entry.modifiers, entry.moved, entry.button));
        }
    });
}

void trackMotion(const Vector2D& position) {
    if (!gesture)
        return;
    const auto delta = position - gesture->origin;
    gesture->moved |= delta.x * delta.x + delta.y * delta.y >= dragThreshold * dragThreshold;
}

void pointerButton(const IPointer::SButtonEvent& event, Event::SCallbackInfo& info) {
    if (event.button != BTN_LEFT && event.button != BTN_RIGHT)
        return;

    const auto position = g_pInputManager->getMouseCoordsInternal();
    const auto modifiers = static_cast<unsigned>(g_pInputManager->getModsFromAllKBs());
    if (event.state == WL_POINTER_BUTTON_STATE_RELEASED && gesture && gesture->button == event.button) {
        trackMotion(position);
        info.cancelled = true;
        queueReport({gesture->address, false, position, modifiers, gesture->moved, event.button});
        gesture.reset();
        return;
    }
    if (event.state != WL_POINTER_BUTTON_STATE_PRESSED || info.cancelled || gesture ||
        g_pSessionLockManager->isSessionLocked() || (PROTO::inputCapture && PROTO::inputCapture->isCaptured()))
        return;

    const auto focus = CWLSurface::fromResource(g_pSeatManager->m_state.pointerFocus.lock());
    if (focus && focus->view() && focus->view()->type() == Desktop::View::VIEW_TYPE_LAYER_SURFACE)
        return;

    const auto window = Desktop::viewState()->hitTest().windowAt(position, Desktop::View::ALLOW_FLOATING);
    const auto role = getRole(window.get());
    if (!role || !window->getWindowMainSurfaceBox().containsPoint(position))
        return;

    if (!role->card || event.button != BTN_LEFT)
        return;

    gesture = Gesture{addressOf(window.get()), position, event.button};
    info.cancelled = true;
    queueReport({gesture->address, true, position, modifiers, false, event.button});
}

uintptr_t readAddress(lua_State* lua) {
    std::string_view input = luaL_checkstring(lua, 1);
    if (input.starts_with("0x"))
        input.remove_prefix(2);
    uintptr_t address = 0;
    const auto [end, error] = std::from_chars(input.data(), input.data() + input.size(), address, 16);
    if (error != std::errc{} || end != input.data() + input.size())
        luaL_argerror(lua, 1, "expected a window address");
    return address;
}

PHLWINDOW findWindow(uintptr_t address) {
    for (const auto& window : Desktop::viewState()->windows()) {
        if (addressOf(window.get()) == address)
            return window;
    }
    return nullptr;
}

void scheduleConfigure(const PHLWINDOW& window) {
    pendingSizes.insert_or_assign(addressOf(window.get()), window->m_self);
    if (configurePending)
        return;

    configurePending = g_pEventLoopManager->doLaterLock([] {
        configurePending.reset();
        const auto batch = std::exchange(pendingSizes, {});
        for (const auto& [_, ref] : batch) {
            if (const auto window = ref.lock(); window && window->mapped()) {
                window->sendWindowSize();
                g_pHyprRenderer->damageWindow(window);
            }
        }
    });
}

void clearRole(uintptr_t address) {
    const auto role = roles.find(address);
    if (role == roles.end())
        return;
    if (role->second.previewSize) {
        std::erase_if(previews, [address](const auto& entry) { return entry.second == address; });
        if (const auto window = role->second.window.lock())
            scheduleConfigure(window);
    }
    roles.erase(role);
}

int luaSet(lua_State* lua) {
    const auto address = readAddress(lua);
    const double width = luaL_checknumber(lua, 2);
    const double height = luaL_checknumber(lua, 3);
    if (!std::isfinite(width) || !std::isfinite(height) || width < 1 || height < 1)
        return luaL_error(lua, "expected positive logical dimensions");

    const auto window = findWindow(address);
    auto* backend = window ? dynamic_cast<CWaylandBackend*>(&window->backend()) : nullptr;
    if (!window || window->backend().parent()) {
        lua_pushboolean(lua, false);
        return 1;
    }

    const auto size = backend ? std::optional{Vector2D{width, height}.floor()} : std::nullopt;
    const auto old = roles.find(address);
    if (backend && (old == roles.end() || old->second.previewSize != size))
        scheduleConfigure(window);
    roles.insert_or_assign(address, Role{window->m_self, size, true, false});
    if (backend)
        previews[backend] = address;
    lua_pushboolean(lua, backend != nullptr);
    return 1;
}

int luaStage(lua_State* lua) {
    const auto address = readAddress(lua);
    clearRole(address);
    if (const auto window = findWindow(address))
        roles.insert_or_assign(address, Role{window->m_self, std::nullopt, false, lua_toboolean(lua, 2) != 0});
    return 0;
}

int luaClear(lua_State* lua) {
    clearRole(readAddress(lua));
    return 0;
}

int luaLoaded(lua_State* lua) {
    lua_pushboolean(lua, true);
    return 1;
}

int luaParent(lua_State* lua) {
    const auto window = findWindow(readAddress(lua));
    if (const auto parent = window ? window->backend().parent() : nullptr; parent && parent->mapped())
        lua_pushfstring(lua, "%p", parent.get());
    else
        lua_pushnil(lua);
    return 1;
}

int luaFocusStage(lua_State* lua) {
    const auto window = findWindow(readAddress(lua));
    const auto role = getRole(window.get());
    if (role && !role->card)
        Desktop::focusState()->fullWindowFocus(window, Desktop::FOCUS_REASON_CLICK);
    return 0;
}

struct HookSpec {
    std::string name;
    std::string signature;
    void* replacement;
    CFunctionHook** hook;
};

const std::array hooks = {
    HookSpec{"configure", "CWaylandBackend::configure(", reinterpret_cast<void*>(&configure), &configureHook},
    HookSpec{"calculateUVForSurface", "IElementRenderer::calculateUVForSurface(", reinterpret_cast<void*>(&calculateUV), &uvHook},
    HookSpec{"getTexBox", "CSurfacePassElement::getTexBox(", reinterpret_cast<void*>(&getTexBox), &boxHook},
    HookSpec{"visibleRegion", "CSurfacePassElement::visibleRegion(", reinterpret_cast<void*>(&visibleRegion), &visibilityHook},
    HookSpec{"damageSurface", "IHyprRenderer::damageSurface(", reinterpret_cast<void*>(&damageSurface), &damageHook},
    HookSpec{"setPointerFocus", "CSeatManager::setPointerFocus(", reinterpret_cast<void*>(&setPointerFocus), &pointerFocusHook},
    HookSpec{"sendPointerMotion", "CSeatManager::sendPointerMotion(", reinterpret_cast<void*>(&sendPointerMotion), &pointerMotionHook},
};

void* findSymbol(const HookSpec& spec) {
    void* address = nullptr;
    for (const auto& match : HyprlandAPI::findFunctionsByName(handle, spec.name)) {
        if (!match.demangled.contains(spec.signature))
            continue;
        if (address)
            throw std::runtime_error("hyprshelf: ambiguous symbol " + spec.signature);
        address = match.address;
    }
    if (!address)
        throw std::runtime_error("hyprshelf: missing symbol " + spec.signature);
    return address;
}

void removeHooks() {
    for (const auto& spec : hooks) {
        if (auto* hook = std::exchange(*spec.hook, nullptr))
            HyprlandAPI::removeFunctionHook(handle, hook);
    }
}
} // namespace

APICALL EXPORT std::string PLUGIN_API_VERSION() {
    return HYPRLAND_API_VERSION;
}

APICALL EXPORT PLUGIN_DESCRIPTION_INFO PLUGIN_INIT(HANDLE pluginHandle) {
    if (GIT_COMMIT_HASH != revision || std::string_view{__hyprland_api_get_hash()} != __hyprland_api_get_client_hash())
        throw std::runtime_error("hyprshelf: incompatible Hyprland build (requires the pinned 0.57.2 revision)");

    handle = pluginHandle;
    std::array<void*, hooks.size()> addresses{};
    for (size_t index = 0; index < hooks.size(); ++index)
        addresses[index] = findSymbol(hooks[index]);

    try {
        for (size_t index = 0; index < hooks.size(); ++index) {
            const auto& spec = hooks[index];
            *spec.hook = HyprlandAPI::createFunctionHook(handle, addresses[index], spec.replacement);
            if (!*spec.hook || !(*spec.hook)->hook())
                throw std::runtime_error("hyprshelf: could not install hook " + spec.signature);
        }
    } catch (...) {
        removeHooks();
        throw;
    }

    if (!HyprlandAPI::addLuaFunction(handle, "hyprshelf", "set", luaSet) ||
        !HyprlandAPI::addLuaFunction(handle, "hyprshelf", "stage", luaStage) ||
        !HyprlandAPI::addLuaFunction(handle, "hyprshelf", "clear", luaClear) ||
        !HyprlandAPI::addLuaFunction(handle, "hyprshelf", "loaded", luaLoaded) ||
        !HyprlandAPI::addLuaFunction(handle, "hyprshelf", "parent", luaParent) ||
        !HyprlandAPI::addLuaFunction(handle, "hyprshelf", "focus_stage", luaFocusStage)) {
        removeHooks();
        throw std::runtime_error("hyprshelf: could not register the Lua API");
    }

    buttons = Event::bus()->m_events.input.mouse.button.listen(pointerButton);
    motion = Event::bus()->m_events.input.mouse.move.listen([](const Vector2D& position, Event::SCallbackInfo&) { trackMotion(position); });
    closeWindow = Event::bus()->m_events.window.close.listen([](PHLWINDOW window) { clearRole(addressOf(window.get())); });
    return {"hyprshelf", "Full-size Wayland previews for HyprShelf", "HyprShelf", "0.1"};
}

APICALL EXPORT void PLUGIN_EXIT() {
    buttons.reset();
    motion.reset();
    closeWindow.reset();
    reportPending.reset();
    configurePending.reset();
    reports.clear();
    gesture.reset();

    auto windows = std::exchange(pendingSizes, {});
    for (const auto& [address, role] : roles) {
        if (role.previewSize)
            windows.insert_or_assign(address, role.window);
    }
    roles.clear();
    previews.clear();
    removeHooks();
    for (const auto& [_, ref] : windows) {
        if (const auto window = ref.lock(); window && window->mapped()) {
            window->sendWindowSize(true);
            g_pHyprRenderer->damageWindow(window);
        }
    }

    for (const char* fn : {"set", "stage", "clear", "loaded", "parent", "focus_stage"})
        HyprlandAPI::removeLuaFunction(handle, "hyprshelf", fn);
}

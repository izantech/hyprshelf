// Adapted from Omarchy Stage's thumbnail renderer. See THIRD_PARTY_NOTICES.md.
#include <hyprland/src/plugins/PluginAPI.hpp>
#include <hyprland/src/animation/AnimationManager.hpp>
#include <hyprland/src/config/ConfigValue.hpp>
#include <hyprland/src/config/shared/animation/AnimationTree.hpp>
#include <hyprland/src/config/shared/workspace/WorkspaceRuleManager.hpp>
#include <hyprland/src/config/lua/ConfigManager.hpp>
#include <hyprland/src/config/lua/LuaCaller.hpp>
#include <hyprland/src/config/lua/objects/LuaMonitor.hpp>
#include <hyprland/src/desktop/state/FocusState.hpp>
#include <hyprland/src/desktop/state/ViewState.hpp>
#include <hyprland/src/desktop/state/WindowState.hpp>
#include <hyprland/src/desktop/view/Group.hpp>
#include <hyprland/src/desktop/view/LayerSurface.hpp>
#include <hyprland/src/desktop/view/Popup.hpp>
#include <hyprland/src/desktop/view/WLSurface.hpp>
#include <hyprland/src/desktop/view/window/WaylandBackend.hpp>
#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/desktop/view/window/WindowGroupMembership.hpp>
#include <hyprland/src/desktop/view/window/WindowPresentation.hpp>
#include <hyprland/src/desktop/rule/windowRule/WindowRuleApplicator.hpp>
#include <hyprland/src/event/EventBus.hpp>
#include <hyprland/src/layout/LayoutManager.hpp>
#include <hyprland/src/layout/algorithm/Algorithm.hpp>
#include <hyprland/src/layout/space/Space.hpp>
#include <hyprland/src/layout/target/WindowTarget.hpp>
#include <hyprland/src/layout/supplementary/WorkspaceAlgoMatcher.hpp>
#include <hyprland/src/managers/SeatManager.hpp>
#include <hyprland/src/managers/SessionLockManager.hpp>
#include <hyprland/src/managers/eventLoop/EventLoopManager.hpp>
#include <hyprland/src/managers/fullscreen/FullscreenController.hpp>
#include <hyprland/src/managers/input/InputManager.hpp>
#include <hyprland/src/output/Monitor.hpp>
#include <hyprland/src/pointer/cursor/CursorShapeOverrideController.hpp>
#include <hyprland/src/protocols/InputCapture.hpp>
#include <hyprland/src/protocols/LayerShell.hpp>
#include <hyprland/src/protocols/core/Compositor.hpp>
#include <hyprland/src/protocols/core/DataDevice.hpp>
#include <hyprland/src/protocols/core/Subcompositor.hpp>
#include <hyprland/src/render/Context.hpp>
#include <hyprland/src/render/ElementRenderer.hpp>
#include <hyprland/src/render/Renderer.hpp>
#include <hyprland/src/render/pass/BorderPassElement.hpp>
#include <hyprland/src/render/pass/RectPassElement.hpp>
#include <hyprland/src/render/pass/SurfacePassElement.hpp>
#include <hyprland/src/workspace/HLWorkspace.hpp>
#include <hyprland/src/state/MonitorState.hpp>
#include <hyprland/src/state/WorkspaceState.hpp>

#include "preferences.hpp"
#include "overview.hpp"
#include "shelf.hpp"
#include <lua.hpp>
#include <linux/input-event-codes.h>

#include <array>
#include <charconv>
#include <format>
#include <numbers>
#include <unordered_set>

#include "labels.hpp"
#include "menu.hpp"

Render::CRenderPass& Shelf::renderPass(const Event::SRenderStageEvent& event) {
    auto& context = event.context->get();
    return context.m_currentPass ? *context.m_currentPass : context.m_pass;
}

bool Shelf::enabled(const PHLWORKSPACE& workspace) {
    const auto space = workspace->space();
    return space && space->algorithm() &&
        Layout::Supplementary::algoMatcher()->getNameForTiledAlgo(space->algorithm()->tiledAlgo().get()) == "lua:hyprshelf";
}

namespace {
using Shelf::addressOf;
using Desktop::View::CWaylandBackend;
using Desktop::View::CWindow;
using Desktop::View::CWLSurface;
using Desktop::View::IGeometric;

constexpr std::string_view revision = "11cbc6c577b84ffb1edf4df3fc5b6128c3ae6947";
constexpr double dragThreshold = 8;
constexpr size_t shortcutCount = 9;

struct Role {
    PHLWINDOWREF window;
    std::optional<Vector2D> previewSize;
    bool card;
    bool grouped;
    const CWaylandBackend* backend;
};

struct Gesture {
    uintptr_t address;
    Vector2D origin;
    Vector2D position;
    CBox source;
    uint32_t button;
    bool card;
    bool clientInitiated;
    bool moved = false;
    bool releasing = false;
};

struct ClientPress {
    PHLWINDOWREF window;
    Vector2D origin;
    unsigned modifiers;
};

struct PointerReport {
    enum class Kind { press, motion, release };

    uintptr_t address;
    Kind kind;
    Vector2D position;
    unsigned modifiers;
    bool moved;
    uint32_t button;
};

struct AnimatedBox {
    PHLANIMVAR<Vector2D> position;
    PHLANIMVAR<Vector2D> size;
    CBox lastDamage;
    int damagePadding = 0;

    CBox frame() const;
    bool moving() const;
    void reset(const CBox& box);
    void moveTo(const CBox& box);
};

struct Projection {
    AnimatedBox box;
    bool returning = false;
    bool focused = false;
};

struct Cue {
    AnimatedBox box;
    PHLANIMVAR<float> alpha;
    std::optional<CBox> destination;
    bool focused = false;
};

HANDLE handle = nullptr;
std::unordered_map<uintptr_t, Role> roles;
std::unordered_map<const CWaylandBackend*, uintptr_t> previews;
std::optional<Gesture> gesture;
std::optional<ClientPress> clientPress;
std::optional<uint32_t> cancelledRelease;
std::string_view hoverCursor;
struct StripResize {
    PHLMONITORREF monitor;
    std::string key;
    std::string edge;
    Vector2D origin;
    double thickness;
    bool moved = false;
};
std::optional<StripResize> stripResize;
bool stripResizeRelease = false;
std::unordered_map<std::string, ShelfMenu::Strip> strips;
std::optional<ShelfMenu::Menu> shelfMenu;
SP<CEventLoopTimer> submenuDelay;
std::unordered_set<uint32_t> menuButtons;
std::vector<std::pair<WP<IKeyboard>, uint32_t>> menuKeys;
CHyprSignalListener menuKey, menuAxis, menuMonitorRemoved, menuMonitorLayout, menuMonitorFocused, menuWorkspaceMove;
std::vector<PointerReport> reports;
std::optional<PointerReport> latestMotion;
std::unordered_map<uintptr_t, Cue> destinations;
bool hasDropDestination = false;
Cue vacancy;
std::unordered_map<uintptr_t, Projection> projections;
PHLANIMVAR<Vector2D> ghostSize;
PHLANIMVAR<float> ghostAlpha;
std::optional<CBox> lastGhost;
UP<SEventLoopDoLaterLock> reportPending;
UP<SEventLoopDoLaterLock> configurePending;
std::unordered_map<uintptr_t, PHLWINDOWREF> pendingSizes;
CHyprSignalListener buttons, motion, closeWindow, renderStage, configReload, lockScreen, workspaceChanged, specialChanged;
CHyprSignalListener labelTitle, labelClass, overviewOpen, overviewMove;

CFunctionHook* configureHook = nullptr;
CFunctionHook* uvHook = nullptr;
CFunctionHook* boxHook = nullptr;
CFunctionHook* visibilityHook = nullptr;
CFunctionHook* opaqueHook = nullptr;
CFunctionHook* renderWindowHook = nullptr;
CFunctionHook* damageHook = nullptr;
CFunctionHook* pointerFocusHook = nullptr;
CFunctionHook* pointerMotionHook = nullptr;
CFunctionHook* beginDragHook = nullptr;
CFunctionHook* keyboardModHook = nullptr;

const Role* getRole(const CWindow* window) {
    if (!window)
        return nullptr;

    const auto role = roles.find(addressOf(window));
    if (role == roles.end() || role->second.window.lock().get() != window)
        return nullptr;

    if (!window->mapped() || window->isFloating() || window->isHidden() || !window->m_workspace ||
        window->backend().parent() || Fullscreen::controller()->hasFullscreen(window->m_workspace))
        return nullptr;

    return Shelf::enabled(window->m_workspace) ? &role->second : nullptr;
}

std::optional<Vector2D> previewSize(const CWindow* window) {
    const auto role = getRole(window);
    return role ? role->previewSize : std::nullopt;
}

std::optional<CBox> projectedBox(const CWindow* window) {
    if (projections.empty())
        return std::nullopt;
    const auto projected = projections.find(addressOf(window));
    if (projected == projections.end() || (projected->second.returning && !projected->second.box.moving()) || !getRole(window))
        return std::nullopt;
    return projected->second.box.frame();
}

bool draggedSource(const CWindow* window) {
    return gesture && gesture->moved && gesture->button == BTN_LEFT && gesture->address == addressOf(window);
}

int effectiveBorderWidth(const CWindow& window) {
    if (window.backend().traits().suggestsNoBorder || !window.m_ruleApplicator->decorate().valueOrDefault())
        return 0;
    return window.presentation().borderSize();
}

Config::CGradientValueData borderGradient(CWindow& window, bool focused) {
    using Gradient = CConfigValue<Config::IComplexConfigValue>;
    static const Gradient active("general:col.active_border");
    static const Gradient inactive("general:col.inactive_border");
    static const Gradient noGroupActive("general:col.nogroup_border_active");
    static const Gradient noGroupInactive("general:col.nogroup_border");
    static const Gradient groupActive("group:col.border_active");
    static const Gradient groupInactive("group:col.border_inactive");
    static const Gradient groupLockedActive("group:col.border_locked_active");
    static const Gradient groupLockedInactive("group:col.border_locked_inactive");

    const Gradient* gradient = focused ? &active : &inactive;
    if (const auto group = window.grouping().group()) {
        const bool locked = group->locked() || Desktop::windowState()->groupsLocked();
        gradient = locked ? (focused ? &groupLockedActive : &groupLockedInactive) : (focused ? &groupActive : &groupInactive);
    } else if (window.grouping().rules() & Desktop::View::GROUP_DENY) {
        gradient = focused ? &noGroupActive : &noGroupInactive;
    }
    const auto& fallback = *static_cast<const Config::CGradientValueData*>(gradient->ptr());
    return focused ? window.m_ruleApplicator->activeBorderColor().valueOr(fallback) : window.m_ruleApplicator->inactiveBorderColor().valueOr(fallback);
}

float sourceOpacity() {
    if (!ghostAlpha)
        return 0.F;
    return std::clamp((1.F - ghostAlpha->value()) / 0.45F, 0.F, 1.F);
}

CBox fitBox(const CBox& area, const CBox& source) {
    if (source.empty())
        return {};
    const auto ratio = area.size() / source.size();
    const auto size = source.size() * std::min(ratio.x, ratio.y);
    return CBox{area.pos() + (area.size() - size) / 2, size};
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
    if (!surface || (!previewSize(window.get()) && !projectedBox(window.get()))) {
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
    auto& data = element->m_data;
    if (draggedSource(data.pWindow.get()) && sourceOpacity() <= 0)
        return {};
    const auto size = previewSize(data.pWindow.get());
    CBox box;
    if (size && data.surface && data.pMonitor && !data.popup) {
        const auto scale = scaleFor(data.pWindow.get(), *size);
        const auto surfacePos = data.localPos * scale;
        const auto surfaceSize = data.mainSurface ? Vector2D{data.w, data.h} : data.surface->m_current.size * scale;
        box = CBox{data.pos - data.pMonitor->m_position + surfacePos, surfaceSize}.noNegativeSize();
    } else
        box = reinterpret_cast<GetTexBox>(boxHook->m_original)(element);

    if (const auto projected = projectedBox(data.pWindow.get()); projected && data.pMonitor) {
        const auto source = data.pWindow->getWindowMainSurfaceBox();
        if (!source.empty()) {
            const auto fitted = fitBox(*projected, source);
            const auto scale = fitted.w / source.w;
            const auto relative = box.pos() + data.pMonitor->m_position - source.pos();
            box = CBox{fitted.pos() - data.pMonitor->m_position + relative * scale, box.size() * scale};
            const int cornerLimit = std::floor(std::min(box.w, box.h) * data.pMonitor->m_scale / 2);
            data.rounding = std::clamp(data.rounding, 0, std::max(0, cornerLimit));
        }
    }
    return box;
}

using VisibleRegion = CRegion (*)(CSurfacePassElement*, Render::CRenderContext&, bool&);
CRegion visibleRegion(CSurfacePassElement* element, Render::CRenderContext& context, bool& cancel) {
    auto region = reinterpret_cast<VisibleRegion>(visibilityHook->m_original)(element, context, cancel);
    const auto& data = element->m_data;
    if (data.pMonitor && ((previewSize(data.pWindow.get()) && !data.popup) || projectedBox(data.pWindow.get()))) {
        const auto offset = getTexBox(element).pos() - (data.pos + data.localPos - data.pMonitor->m_position);
        region.translate(offset * data.pMonitor->m_scale);
    }
    return region;
}

using OpaqueRegion = CRegion (*)(CSurfacePassElement*, Render::CRenderContext&);
CRegion opaqueRegion(CSurfacePassElement* element, Render::CRenderContext& context) {
    if (draggedSource(element->m_data.pWindow.get()) || projectedBox(element->m_data.pWindow.get()))
        return {};
    return reinterpret_cast<OpaqueRegion>(opaqueHook->m_original)(element, context);
}

using RenderWindow = void (*)(Render::IHyprRenderer*, Render::CRenderContext&, PHLWINDOW, PHLMONITOR,
                              const Render::SWindowRenderPresentation&, const Time::steady_tp&, bool,
                              Render::eRenderPassMode, bool, bool);
void renderWindow(Render::IHyprRenderer* renderer, Render::CRenderContext& context, PHLWINDOW window, PHLMONITOR monitor,
                  const Render::SWindowRenderPresentation& presentation, const Time::steady_tp& time, bool decorate,
                  Render::eRenderPassMode mode, bool ignorePosition, bool standalone) {
    const auto original = reinterpret_cast<RenderWindow>(renderWindowHook->m_original);
    if (draggedSource(window.get())) {
        auto fading = presentation;
        fading.fadeAlpha *= sourceOpacity();
        original(renderer, context, window, monitor, fading, time, false, mode, ignorePosition, standalone);
        return;
    }
    original(renderer, context, window, monitor, presentation, time, decorate && !projectedBox(window.get()), mode, ignorePosition, standalone);
}

PHLWINDOW surfaceOwner(const SP<CWLSurfaceResource>& surface) {
    if (!surface)
        return nullptr;

    const auto wl = CWLSurface::fromResource(surface);
    const auto view = wl ? wl->view() : nullptr;
    if (!view)
        return nullptr;

    auto window = CWindow::fromView(view);
    if (!window) {
        if (const auto popup = Desktop::View::CPopup::fromView(view)) {
            window = popup->windowOwner();
        } else if (view->type() == Desktop::View::VIEW_TYPE_SUBSURFACE && surface->m_role->role() == SURFACE_ROLE_SUBSURFACE) {
            const auto subsurface = static_cast<CSubsurfaceRole*>(surface->m_role.get())->m_subsurface.lock();
            const auto root = subsurface ? subsurface->t1Parent() : nullptr;
            const auto rootView = root ? CWLSurface::fromResource(root) : nullptr;
            window = rootView ? CWindow::fromView(rootView->view()) : nullptr;
            if (window && window->backend().surface() != root)
                return nullptr;
        }
    }
    return window;
}

PHLWINDOW cardOwner(const SP<CWLSurfaceResource>& surface) {
    if (roles.empty())
        return nullptr;
    const auto window = surfaceOwner(surface);
    const auto role = getRole(window.get());
    return role && role->card ? window : nullptr;
}

using DamageSurface = void (*)(Render::IHyprRenderer*, SP<CWLSurfaceResource>, double, double, double);
void damageSurface(Render::IHyprRenderer* renderer, SP<CWLSurfaceResource> surface, double x, double y, double scale) {
    const auto window = roles.empty() && !Overview::visible() ? nullptr : surfaceOwner(surface);
    if (window) {
        Overview::damageWindow(window);
        const auto projected = projectedBox(window.get());
        if (projected)
            renderer->damageBox(*projected);
        if (projected || previewSize(window.get())) {
            renderer->damageWindow(window);
            return;
        }
    }
    reinterpret_cast<DamageSurface>(damageHook->m_original)(renderer, surface, x, y, scale);
}

PHLMONITOR monitorAt(const Vector2D& position) {
    return State::monitorState()->query().vec(position).run();
}

PHLWORKSPACE visibleWorkspace(const PHLMONITOR& monitor) {
    if (!monitor)
        return {};
    return monitor->m_activeSpecialWorkspace ? monitor->m_activeSpecialWorkspace : monitor->m_activeWorkspace;
}

std::string workspaceKey(const PHLWORKSPACE& workspace) {
    if (workspace->type() == Workspace::eWorkspaceType::SPECIAL)
        return workspace->addressableName();
    const auto id = workspace->id();
    if (const auto numbered = std::get_if<Workspace::SWorkspaceNumberedID>(&id))
        return std::to_string(numbered->value);
    return "name:" + workspace->addressableName();
}

std::string visibleStripKey(const PHLMONITOR& monitor) {
    const auto workspace = visibleWorkspace(monitor);
    return workspace && !Fullscreen::controller()->hasFullscreen(workspace) ? workspaceKey(workspace) : "";
}

const ShelfMenu::Card* stripCardAt(const ShelfMenu::Strip& strip, const Vector2D& position) {
    const auto match = std::ranges::find_if(strip.cards, [&](const auto& card) { return card.box.containsPoint(position); });
    return match == strip.cards.end() ? nullptr : &*match;
}

const ShelfMenu::Strip* visibleStrip(const Vector2D& position) {
    const auto strip = strips.find(visibleStripKey(monitorAt(position)));
    return strip == strips.end() ? nullptr : &strip->second;
}

PHLLS layerOwner(const SP<CWLSurfaceResource>& surface) {
    const auto wl = surface ? CWLSurface::fromResource(surface) : nullptr;
    const auto view = wl ? wl->view() : nullptr;
    if (!view)
        return nullptr;
    if (const auto popup = Desktop::View::CPopup::fromView(view))
        return popup->layerOwner();
    if (view->type() == Desktop::View::VIEW_TYPE_SUBSURFACE && surface->m_role->role() == SURFACE_ROLE_SUBSURFACE) {
        const auto subsurface = static_cast<CSubsurfaceRole*>(surface->m_role.get())->m_subsurface.lock();
        return subsurface ? layerOwner(subsurface->t1Parent()) : nullptr;
    }
    return Desktop::View::CLayerSurface::fromView(view);
}

bool menuInputAvailable() {
    if (g_pSessionLockManager->isSessionLocked() || g_pSeatManager->m_seatGrab ||
        g_layoutManager->dragController()->target() || (PROTO::inputCapture && PROTO::inputCapture->isCaptured()) ||
        (PROTO::data && PROTO::data->dndActive()))
        return false;
    const auto layer = layerOwner(g_pSeatManager->m_state.keyboardFocus.lock());
    return !layer || layer->m_keyboardInteractivity != ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE;
}

bool horizontalStrip(std::string_view edge) {
    return edge == "top" || edge == "bottom";
}

bool stripResizeHit(const ShelfMenu::Strip& strip, const Vector2D& position) {
    if (strip.collapse && strip.cards.empty())
        return false;
    const auto& box = strip.box;
    constexpr double handleWidth = 6;
    if (horizontalStrip(strip.edge))
        return position.x >= box.x && position.x < box.x + box.w &&
            std::abs(position.y - (strip.edge == "top" ? box.y + box.h : box.y)) <= handleWidth;
    return position.y >= box.y && position.y < box.y + box.h &&
        std::abs(position.x - (strip.edge == "left" ? box.x + box.w : box.x)) <= handleWidth;
}

using SetPointerFocus = void (*)(CSeatManager*, SP<CWLSurfaceResource>, const Vector2D&);
void setHoverCursor(std::string_view cursor) {
    if (hoverCursor == cursor)
        return;
    hoverCursor = cursor;
    if (cursor.empty())
        Pointer::Cursor::overrideController->unsetOverride(Pointer::Cursor::CURSOR_OVERRIDE_DND);
    else
        Pointer::Cursor::overrideController->setOverride(std::string{cursor}, Pointer::Cursor::CURSOR_OVERRIDE_DND);
}

void setCardHover(bool hovering) {
    setHoverCursor(hovering ? "grab" : "");
}

void setPointerFocus(CSeatManager* seat, SP<CWLSurfaceResource> surface, const Vector2D& position) {
    if (Overview::visible()) {
        reinterpret_cast<SetPointerFocus>(pointerFocusHook->m_original)(seat, nullptr, position);
        return;
    }
    const auto card = cardOwner(surface);
    const auto cursor = g_pInputManager->getMouseCoordsInternal();
    const auto focus = surface ? CWLSurface::fromResource(surface) : nullptr;
    const auto layer = layerOwner(surface);
    const bool interactive = menuInputAvailable();
    const auto window = focus && focus->view() ? CWindow::fromView(focus->view()) : nullptr;
    const auto strip = interactive && (!layer || layer->m_layer < ZWLR_LAYER_SHELL_V1_LAYER_TOP) &&
        !(window && window->isFloating()) ? visibleStrip(cursor) : nullptr;
    const bool cardHit = strip && stripCardAt(*strip, cursor);
    if (!gesture && !stripResize) {
        if (strip && !shelfMenu && stripResizeHit(*strip, cursor))
            setHoverCursor(horizontalStrip(strip->edge) ? "ns-resize" : "ew-resize");
        else
            setCardHover(interactive && !shelfMenu && (cardHit || (card && card->getWindowMainSurfaceBox().containsPoint(cursor))));
    }
    reinterpret_cast<SetPointerFocus>(pointerFocusHook->m_original)(seat, card || cardHit || (interactive && shelfMenu && !layer) ? nullptr : surface, position);
}

using SendPointerMotion = void (*)(CSeatManager*, uint32_t, const Vector2D&);
void sendPointerMotion(CSeatManager* seat, uint32_t time, const Vector2D& position) {
    if (cardOwner(seat->m_state.pointerFocus.lock())) {
        seat->setPointerFocus(nullptr, {});
        return;
    }
    reinterpret_cast<SendPointerMotion>(pointerMotionHook->m_original)(seat, time, position);
}

std::optional<CBox> ghostBox() {
    if (!gesture || !gesture->moved || gesture->button != BTN_LEFT || gesture->source.empty())
        return std::nullopt;
    const auto source = gesture->source.size();
    const auto size = ghostSize ? ghostSize->value().clamp({}, source) : source;
    const auto anchor = ((gesture->origin - gesture->source.pos()) / source).clamp({}, {1, 1});
    return CBox{gesture->position - anchor * size, size};
}

void damage(const std::optional<CBox>& box, int padding = 0) {
    if (box)
        g_pHyprRenderer->damageBox(box->copy().expand(3 + padding));
}

void cancelSubmenuDelay() {
    if (submenuDelay)
        g_pEventLoopManager->removeTimer(std::exchange(submenuDelay, {}));
}

void dismissMenu() {
    cancelSubmenuDelay();
    if (!shelfMenu)
        return;
    damage(shelfMenu->root.box);
    if (shelfMenu->child) damage(shelfMenu->child->box);
    shelfMenu.reset();
    Pointer::Cursor::overrideController->unsetOverride(Pointer::Cursor::CURSOR_OVERRIDE_DND);
    g_pInputManager->refocusPointer();
}

bool menuAvailable(const ShelfMenu::Menu& menu) {
    if (!menuInputAvailable())
        return false;
    const auto monitor = menu.monitor.lock();
    const auto strip = strips.find(menu.key);
    if (!monitor || monitorAt(menu.anchor) != monitor || visibleStripKey(monitor) != menu.key || strip == strips.end())
        return false;
    const auto card = stripCardAt(strip->second, menu.anchor);
    return card ? card->members == menu.members : menu.members.empty() && strip->second.box.containsPoint(menu.anchor);
}

void validateMenu() {
    if (shelfMenu && !menuAvailable(*shelfMenu))
        dismissMenu();
}

void layoutMenu(ShelfMenu::Menu& menu, ShelfMenu::Page page, bool selectFirst) {
    using enum ShelfMenu::Page;
    if (menu.child) damage(menu.child->box);
    auto& panel = page == main ? menu.root : menu.child.emplace();
    panel.page = page;
    if (page == main) {
        if (!menu.members.empty()) {
            panel.rows.push_back({"Show", "show"});
            panel.rows.push_back({"Join stage", "join"});
            if (menu.members.size() > 1)
                panel.rows.push_back({"Separate windows", "split"});
        }
        panel.rows.push_back({"Strip position", nullptr, position});
        if (menu.members.size() == 1)
            panel.rows.push_back({"Close", "close", {}, nullptr, menu.members.front().id, true});
        else if (menu.members.size() > 1)
            panel.rows.push_back({"Close", nullptr, close, nullptr, {}, true});
    } else if (page == position) {
        const auto& current = strips.at(menu.key).edge;
        for (const auto& [label, edge] : {std::pair{"Left", "left"}, {"Right", "right"}, {"Top", "top"}, {"Bottom", "bottom"}})
            panel.rows.push_back({current == edge ? std::string{label} + "  ✓" : label, "position", {}, edge});
        panel.rows.push_back({strips.at(menu.key).collapse ? "Always show strip" : "Hide when empty", "collapse"});
    } else {
        for (const auto& member : menu.members) {
            const auto role = roles.find(member.address);
            const auto window = role != roles.end() ? role->second.window.lock() : PHLWINDOW{};
            if (!window)
                continue;
            auto label = ShelfLabels::displayName(window);
            const auto& title = window->metadata().title();
            if (!title.empty() && title != label)
                label += " — " + title;
            panel.rows.push_back({std::move(label), "close", {}, nullptr, member.id, true});
        }
        panel.rows.push_back({"Close entire group", "close_group", {}, nullptr, {}, true});
    }

    const auto monitor = menu.monitor.lock();
    const auto size = monitor->m_size;
    const auto origin = monitor->m_position;
    constexpr double padding = 6;
    double width = std::min(218.0, (size.x - 2 * padding) / 2);
    panel.rowHeight = std::min(34.0, (size.y - 4 * padding) / panel.rows.size());
    const double height = panel.rowHeight * panel.rows.size() + 2 * padding;
    const auto beside = [&](double anchor, double start, double available, double extent) {
        const auto end = start + available - padding - extent;
        const auto preferred = anchor + 8 <= end ? anchor + 8 : anchor - extent - 8;
        return std::clamp(preferred, start + padding, end);
    };
    if (page == main) {
        panel.box = {beside(menu.anchor.x, origin.x, size.x, width), beside(menu.anchor.y, origin.y, size.y, height), width, height};
    } else {
        const auto& root = menu.root.box;
        const auto right = origin.x + size.x - padding - (root.x + root.w);
        const auto left = root.x - origin.x - padding;
        const double preferred = page == close ? 320 : 200;
        const bool opensRight = right >= preferred || right >= left;
        width = std::min(preferred, opensRight ? right : left);
        const auto rowY = root.y + *menu.root.selected * menu.root.rowHeight;
        panel.box = {opensRight ? root.x + root.w : root.x - width,
                     std::clamp(rowY, origin.y + padding, origin.y + size.y - height - padding), width, height};
    }
    panel.selected = selectFirst ? std::optional<size_t>{0} : std::nullopt;
    damage(panel.box);
}

void callShelfCallback(const char* name, const auto& pushArguments) {
    const auto manager = Config::Lua::mgr();
    if (!manager)
        return;
    auto& caller = manager->caller();
    auto* lua = caller.state();
    const int base = lua_gettop(lua);
    luaL_getsubtable(lua, LUA_REGISTRYINDEX, LUA_LOADED_TABLE);
    lua_getfield(lua, -1, "hyprshelf");
    if (!lua_istable(lua, -1) || lua_getfield(lua, -1, name) != LUA_TFUNCTION) {
        lua_settop(lua, base);
        return;
    }

    const int count = pushArguments(lua);
    (void)caller.callPushed(count, Config::Lua::CLuaCaller::LUA_TIMEOUT_EVENT_CALLBACK_MS, name);
    lua_settop(lua, base);
}

void callMenuAction(const ShelfMenu::Menu& menu, const ShelfMenu::Row& row) {
    callShelfCallback("menu_action", [&](lua_State* lua) {
        lua_pushlstring(lua, menu.key.data(), menu.key.size());
        lua_pushstring(lua, row.action);
        lua_createtable(lua, menu.members.size(), 0);
        for (size_t i = 0; i < menu.members.size(); ++i) {
            const auto& id = menu.members[i].id;
            lua_pushlstring(lua, id.data(), id.size());
            lua_rawseti(lua, -2, i + 1);
        }
        if (row.edge)
            lua_pushstring(lua, row.edge);
        else if (row.member)
            lua_pushlstring(lua, row.member->data(), row.member->size());
        else
            lua_pushnil(lua);
        return 4;
    });
}

void callStripResize(const std::string& key, double size, const char* phase) {
    callShelfCallback("resize_strip", [&](lua_State* lua) {
        lua_pushlstring(lua, key.data(), key.size());
        lua_pushnumber(lua, size);
        lua_pushstring(lua, phase);
        return 3;
    });
}

void cancelStripResize() {
    const auto resize = std::exchange(stripResize, std::nullopt);
    if (!resize)
        return;
    if (resize->moved)
        callStripResize(resize->key, 0, "cancel");
    setHoverCursor("");
}

bool trackStripResize(const Vector2D& position, bool finish = false) {
    if (!stripResize)
        return false;
    const auto resize = *stripResize;
    const auto strip = strips.find(resize.key);
    if (!menuInputAvailable() || visibleStripKey(resize.monitor.lock()) != resize.key ||
        strip == strips.end() || strip->second.edge != resize.edge ||
        (strip->second.collapse && strip->second.cards.empty())) {
        cancelStripResize();
        return true;
    }
    const bool horizontal = horizontalStrip(resize.edge);
    const auto delta = horizontal ? position.y - resize.origin.y : position.x - resize.origin.x;
    const bool moved = resize.moved || std::abs(delta) >= 2;
    if (finish)
        stripResize.reset();
    else
        stripResize->moved = moved;
    if (moved) {
        const auto direction = resize.edge == "left" || resize.edge == "top" ? 1 : -1;
        callStripResize(resize.key, std::max(1.0, resize.thickness + delta * direction), finish ? "finish" : "move");
    }
    if (finish)
        setHoverCursor("");
    return true;
}

CBox menuRowBox(const ShelfMenu::Panel& panel, size_t index) {
    return {panel.box.x + 6, panel.box.y + 6 + index * panel.rowHeight, panel.box.w - 12, panel.rowHeight};
}

const ShelfMenu::Panel* panelAt(const Vector2D& position) {
    const auto& menu = *shelfMenu;
    if (menu.child && menu.child->box.containsPoint(position))
        return &*menu.child;
    return menu.root.box.containsPoint(position) ? &menu.root : nullptr;
}

std::optional<ShelfMenu::Hit> menuRowAt(const Vector2D& position) {
    if (const auto* panel = panelAt(position)) {
        for (size_t index = 0; index < panel->rows.size(); ++index) {
            if (menuRowBox(*panel, index).containsPoint(position))
                return ShelfMenu::Hit{panel->page, index};
        }
    }
    return std::nullopt;
}

void selectMenuRow(ShelfMenu::Panel& panel, std::optional<size_t> index) {
    if (panel.selected != index) {
        panel.selected = index;
        damage(panel.box);
    }
}

void closeSubmenu(ShelfMenu::Menu& menu) {
    if (menu.child) {
        damage(menu.child->box);
        menu.child.reset();
    }
}

void hoverMenu(const Vector2D& position, bool allowDelay = true) {
    auto& menu = *shelfMenu;
    const auto hit = menuRowAt(position);
    if (!hit) {
        cancelSubmenuDelay();
        if (menu.child) selectMenuRow(*menu.child, std::nullopt);
        else selectMenuRow(menu.root, std::nullopt);
        return;
    }
    if (hit->page != ShelfMenu::Page::main) {
        cancelSubmenuDelay();
        selectMenuRow(*menu.child, hit->index);
        return;
    }
    if (allowDelay && menu.child && menu.root.selected != hit->index) {
        if (!submenuDelay) {
            submenuDelay = makeShared<CEventLoopTimer>(std::chrono::milliseconds(220), [](auto, void*) {
                cancelSubmenuDelay();
                validateMenu();
                if (shelfMenu) hoverMenu(g_pInputManager->getMouseCoordsInternal(), false);
            }, nullptr);
            g_pEventLoopManager->addTimer(submenuDelay);
        }
        return;
    }
    cancelSubmenuDelay();
    const auto submenu = menu.root.rows[hit->index].submenu;
    selectMenuRow(menu.root, hit->index);
    if (!submenu)
        closeSubmenu(menu);
    else if (!menu.child || menu.child->page != *submenu)
        layoutMenu(menu, *submenu, false);
    else
        selectMenuRow(*menu.child, std::nullopt);
}

void activateMenuRow(ShelfMenu::Hit hit, bool keyboard = false) {
    auto& menu = *shelfMenu;
    auto& panel = hit.page == ShelfMenu::Page::main ? menu.root : *menu.child;
    const auto row = panel.rows[hit.index];
    if (row.submenu) {
        selectMenuRow(menu.root, hit.index);
        layoutMenu(menu, *row.submenu, keyboard);
        return;
    }
    const auto target = menu;
    dismissMenu();
    if (menuAvailable(target))
        callMenuAction(target, row);
}

unsigned menuModifiers() {
    constexpr auto modifiers = Input::HL_MODIFIER_SHIFT | Input::HL_MODIFIER_CTRL | Input::HL_MODIFIER_ALT |
        Input::HL_MODIFIER_META | Input::HL_MODIFIER_MOD3 | Input::HL_MODIFIER_MOD5;
    return static_cast<unsigned>(g_pInputManager->getModsFromAllKBs() & modifiers);
}

void menuKeyboard(const IKeyboard::SKeyEvent& event, Event::SCallbackInfo& info) {
    if (event.state == WL_KEYBOARD_KEY_STATE_RELEASED) {
        bool matched = false;
        std::erase_if(menuKeys, [&](const auto& pending) {
            const auto keyboard = pending.first.lock();
            if (keyboard && pending.second == event.keycode && !keyboard->getPressed(event.keycode)) {
                matched = true;
                return true;
            }
            return !keyboard;
        });
        info.cancelled |= matched;
        return;
    }

    validateMenu();
    if ((!shelfMenu && !stripResize && !Overview::visible()) || info.cancelled)
        return;

    const auto active = g_pSeatManager->m_keyboard.lock();
    const auto& devices = g_pInputManager->m_keyboards;
    const auto source = std::ranges::find_if(devices, [&](const auto& keyboard) {
        return keyboard->getPressed(event.keycode);
    });
    const auto keyboard = active && active->getPressed(event.keycode) ? active :
        source != devices.end() ? *source : nullptr;
    if (!keyboard || !keyboard->m_xkbState)
        return;

    const auto symbol = xkb_state_key_get_one_sym(keyboard->m_xkbState, event.keycode + 8);
    if (stripResize) {
        if (symbol == XKB_KEY_Escape) {
            menuKeys.emplace_back(keyboard, event.keycode);
            info.cancelled = true;
            cancelStripResize();
            g_pInputManager->refocusPointer();
        }
        return;
    }
    if (Overview::visible()) {
        if (Overview::key(symbol, menuModifiers())) {
            menuKeys.emplace_back(keyboard, event.keycode);
            info.cancelled = true;
            if (!Overview::visible())
                g_pInputManager->refocusPointer();
        }
        return;
    }
    switch (symbol) {
        case XKB_KEY_Shift_L:
        case XKB_KEY_Shift_R:
        case XKB_KEY_Control_L:
        case XKB_KEY_Control_R:
        case XKB_KEY_Caps_Lock:
        case XKB_KEY_Num_Lock:
        case XKB_KEY_Alt_L:
        case XKB_KEY_Alt_R:
        case XKB_KEY_Super_L:
        case XKB_KEY_Super_R:
        case XKB_KEY_Meta_L:
        case XKB_KEY_Meta_R:
        case XKB_KEY_Hyper_L:
        case XKB_KEY_Hyper_R:
        case XKB_KEY_ISO_Level3_Shift:
        case XKB_KEY_ISO_Level5_Shift:
            return;
    }
    menuKeys.emplace_back(keyboard, event.keycode);
    info.cancelled = true;
    if (menuModifiers() && symbol != XKB_KEY_Escape)
        return;

    auto& menu = *shelfMenu;
    cancelSubmenuDelay();
    auto& panel = menu.child ? *menu.child : menu.root;
    const auto selected = panel.selected;
    const auto count = panel.rows.size();
    switch (symbol) {
        case XKB_KEY_Escape: dismissMenu(); break;
        case XKB_KEY_Up: selectMenuRow(panel, selected ? (*selected + count - 1) % count : count - 1); break;
        case XKB_KEY_Down: selectMenuRow(panel, selected ? (*selected + 1) % count : 0); break;
        case XKB_KEY_Left:
            closeSubmenu(menu);
            break;
        case XKB_KEY_Right:
            if (menu.child && !selected)
                selectMenuRow(panel, 0);
            else if (selected && panel.rows[*selected].submenu)
                activateMenuRow({panel.page, *selected}, true);
            break;
        case XKB_KEY_Return:
        case XKB_KEY_KP_Enter:
        case XKB_KEY_space:
            if (selected)
                activateMenuRow({panel.page, *selected}, true);
            break;
        default: break;
    }
}

bool cardShortcutsHeld() {
    constexpr auto shortcut = Input::HL_MODIFIER_META | Input::HL_MODIFIER_ALT;
    constexpr auto modifiers = shortcut | Input::HL_MODIFIER_SHIFT | Input::HL_MODIFIER_CTRL |
        Input::HL_MODIFIER_MOD3 | Input::HL_MODIFIER_MOD5;
    return (g_pInputManager->getModsFromAllKBs() & modifiers) == shortcut;
}

void forEachShortcut(const ShelfMenu::Strip& strip, const auto& visit) {
    for (size_t index = 0; index < std::min(shortcutCount, strip.cards.size()); ++index) {
        const auto& card = strip.cards[index].box;
        const auto side = std::min({24.0, card.w - 4, card.h - 4});
        if (side >= 10)
            visit(index, CBox{card.x + 2, card.y + 2, side, side});
    }
}

void damageCardShortcuts(const ShelfMenu::Strip& strip) {
    forEachShortcut(strip, [](size_t, const CBox& box) { damage(box, 1); });
}

void damageFocusedShortcuts() {
    const auto strip = strips.find(visibleStripKey(Desktop::focusState()->monitor()));
    if (strip != strips.end())
        damageCardShortcuts(strip->second);
}

void keyboardMod(CInputManager* input, SP<IKeyboard> keyboard) {
    using Original = void (*)(CInputManager*, SP<IKeyboard>);
    const bool wasHeld = cardShortcutsHeld();
    reinterpret_cast<Original>(keyboardModHook->m_original)(input, std::move(keyboard));
    if (wasHeld != cardShortcutsHeld())
        damageFocusedShortcuts();
}

CBox monitorPixels(const Event::SRenderStageEvent& event, const CBox& box) {
    return box.copy().translate(-event.monitor->m_position).scale(event.monitor->m_scale).round();
}

CBox drawRoundedBox(const Event::SRenderStageEvent& event, const CBox& box, const CHyprColor& color, double radius) {
    auto& pass = Shelf::renderPass(event);
    CRectPassElement::SRectData data;
    data.box = monitorPixels(event, box);
    data.color = color;
    data.round = std::round(radius * event.monitor->m_scale);
    pass.add(makeUnique<CRectPassElement>(data));
    return data.box;
}

void drawCardShortcuts(const Event::SRenderStageEvent& event) {
    if (event.stage != RENDER_POST_WINDOWS || !event.context || !event.monitor ||
        event.monitor != Desktop::focusState()->monitor() || !cardShortcutsHeld() ||
        g_pSessionLockManager->isSessionLocked())
        return;

    const auto strip = strips.find(visibleStripKey(event.monitor));
    if (strip == strips.end())
        return;

    forEachShortcut(strip->second, [&](size_t index, const CBox& box) {
        const auto pixels = drawRoundedBox(event, box, CHyprColor{0xff171c24}, 5);
        ShelfLabels::drawText(event, pixels, std::to_string(index + 1), CHyprColor{0xfff4f6fa},
                              std::min(14.0, box.w * 0.68), true, true);
    });
}

void drawMenu(const Event::SRenderStageEvent& event) {
    if (event.stage != RENDER_POST_WINDOWS || !event.context || !shelfMenu || shelfMenu->monitor.lock() != event.monitor)
        return;
    validateMenu();
    if (!shelfMenu)
        return;

    const auto drawPanel = [&](const ShelfMenu::Panel& panel) {
        drawRoundedBox(event, panel.box, {0.23F, 0.27F, 0.34F, 1.F}, 10);
        drawRoundedBox(event, panel.box.copy().expand(-1), {0.08F, 0.10F, 0.14F, 1.F}, 9);
        for (size_t index = 0; index < panel.rows.size(); ++index) {
            const auto& row = panel.rows[index];
            const auto box = menuRowBox(panel, index);
            if (panel.selected == index)
                drawRoundedBox(event, box, {0.24F, 0.35F, 0.49F, 1.F}, 6);
            const CHyprColor color = row.destructive ? CHyprColor{1.F, 0.65F, 0.65F, 1.F} : CHyprColor{0.94F, 0.95F, 0.97F, 1.F};
            const bool arrow = row.submenu && *row.submenu != ShelfMenu::Page::main;
            ShelfLabels::drawText(event, monitorPixels(event, {box.x + 10, box.y, box.w - (arrow ? 34 : 20), box.h}), row.label, color, 13);
            if (arrow)
                ShelfLabels::drawText(event, monitorPixels(event, {box.x + box.w - 23, box.y, 16, box.h}), "›", color, 15);
        }
    };
    drawPanel(shelfMenu->root);
    if (shelfMenu->child) drawPanel(*shelfMenu->child);
}

bool menuPointer(const IPointer::SButtonEvent& event, const Vector2D& position, Event::SCallbackInfo& info) {
    if (event.state == WL_POINTER_BUTTON_STATE_RELEASED && menuButtons.erase(event.button)) {
        info.cancelled = true;
        validateMenu();
        if (shelfMenu && event.button == BTN_LEFT) {
            const auto pressed = std::exchange(shelfMenu->pressed, std::nullopt);
            if (pressed && pressed == menuRowAt(position))
                activateMenuRow(*pressed);
        }
        return true;
    }
    validateMenu();
    if (!shelfMenu || event.state != WL_POINTER_BUTTON_STATE_PRESSED || info.cancelled)
        return false;
    cancelSubmenuDelay();
    if (event.button != BTN_LEFT || !panelAt(position))
        dismissMenu();
    else
        shelfMenu->pressed = menuRowAt(position);
    menuButtons.insert(event.button);
    info.cancelled = true;
    return true;
}

template <Animable Value>
void moveAnimation(PHLANIMVAR<Value>& variable, const Value& target) {
    static const auto enabled = CConfigValue<Config::INTEGER>("animations:enabled");
    if (*enabled && variable->enabled())
        *variable = target;
    else if (variable->value() != target || variable->goal() != target)
        variable->setValueAndWarp(target);
}

CBox AnimatedBox::frame() const {
    return CBox{position->value(), size->value()}.noNegativeSize();
}

bool AnimatedBox::moving() const {
    return position->isBeingAnimated() || size->isBeingAnimated();
}

void AnimatedBox::reset(const CBox& box) {
    const auto config = Config::animationTree()->getAnimationPropertyConfig("windowsMove");
    Animation::mgr()->createAnimation(box.pos(), position, config, AVARDAMAGE_NONE);
    Animation::mgr()->createAnimation(box.size(), size, config, AVARDAMAGE_NONE);
    lastDamage = box;
    const auto update = [this](auto) {
        damage(lastDamage, damagePadding);
        lastDamage = frame();
        damage(lastDamage, damagePadding);
    };
    position->setUpdateCallback(update);
    size->setUpdateCallback(update);
}

void AnimatedBox::moveTo(const CBox& box) {
    moveAnimation(position, box.pos());
    moveAnimation(size, box.size());
}

void damageCue(const Cue& cue) {
    if (cue.alpha)
        damage(cue.box.frame(), cue.box.damagePadding);
}

void damageGhost() {
    damage(lastGhost);
    lastGhost = ghostBox();
    damage(lastGhost);
}

void startGhost() {
    if (gesture->source.empty())
        return;
    const auto size = gesture->source.size();
    const auto scale = std::min({1.0, 240.0 / size.x, 180.0 / size.y});
    Animation::mgr()->createAnimation(size, ghostSize, Config::animationTree()->getAnimationPropertyConfig("windowsMove"), AVARDAMAGE_NONE);
    Animation::mgr()->createAnimation(0.55F, ghostAlpha, Config::animationTree()->getAnimationPropertyConfig("fadeIn"), AVARDAMAGE_NONE);
    ghostSize->setUpdateCallback([](auto) { damageGhost(); });
    ghostAlpha->setUpdateCallback([](auto) {
        damageGhost();
        if (gesture)
            damage(gesture->source);
    });
    moveAnimation(ghostSize, size * scale);
    moveAnimation(ghostAlpha, 1.0F);
}

void damageProjections() {
    for (const auto& [address, projected] : projections) {
        damage(projected.box.frame(), projected.box.damagePadding);
        if (const auto role = roles.find(address); role != roles.end()) {
            if (const auto window = role->second.window.lock())
                g_pHyprRenderer->damageWindow(window);
        }
    }
}

void damageDraggedSource() {
    damage(gesture->source);
    if (const auto role = roles.find(gesture->address); role != roles.end()) {
        if (const auto window = role->second.window.lock())
            g_pHyprRenderer->damageWindow(window);
    }
}

void clearDragVisuals() {
    ShelfLabels::clearProjection();
    damage(lastGhost);
    for (const auto& [_, cue] : destinations)
        damageCue(cue);
    damageCue(vacancy);
    damageProjections();
    if (gesture && (gesture->moved || gesture->card)) {
        if (gesture->moved)
            damageDraggedSource();
        Pointer::Cursor::overrideController->unsetOverride(Pointer::Cursor::CURSOR_OVERRIDE_DND);
    }
    lastGhost.reset();
    ghostSize.reset();
    ghostAlpha.reset();
    destinations.clear();
    hasDropDestination = false;
    vacancy = {};
    projections.clear();
}

void cancelGesture() {
    if (gesture && !gesture->releasing && !gesture->clientInitiated)
        cancelledRelease = gesture->button;
    clearDragVisuals();
    gesture.reset();
    clientPress.reset();
    setCardHover(false);
    latestMotion.reset();
    reports.clear();
    reportPending.reset();
}

bool gestureAvailable() {
    if (!gesture || g_pSessionLockManager->isSessionLocked())
        return false;
    const auto role = roles.find(gesture->address);
    const auto window = role == roles.end() ? PHLWINDOW{} : role->second.window.lock();
    if (!getRole(window.get()))
        return false;
    const auto monitor = window->m_workspace->m_monitor.lock();
    return visibleWorkspace(monitor) == window->m_workspace;
}

void cancelUnavailableGesture() {
    if (gesture && !gestureAvailable()) {
        cancelGesture();
    }
}

void workspaceVisibilityChanged() {
    Overview::invalidate();
    validateMenu();
    if (stripResize && visibleStripKey(stripResize->monitor.lock()) != stripResize->key)
        cancelStripResize();
    cancelUnavailableGesture();
    setCardHover(false);
}

void drawDragVisuals(const Event::SRenderStageEvent& event) {
    if (!gesture || !gesture->moved || (event.stage != RENDER_PRE_WINDOWS && event.stage != RENDER_POST_WINDOWS) || !event.context || !event.monitor)
        return;
    if (!gestureAvailable())
        return;

    auto& pass = Shelf::renderPass(event);
    const CBox bounds{event.monitor->m_position, event.monitor->m_size};
    const auto scale = event.monitor->m_scale;
    const auto pixels = [&](const CBox& rect) { return rect.copy().translate(-bounds.pos()).scale(scale).round(); };
    const auto radius = [](CWindow& window, const CBox& box, double scale) {
        return static_cast<int>(std::clamp<double>(window.presentation().rounding() * scale - 1, 0, std::min(box.w, box.h) / 2));
    };
    const auto draw = [&](const CBox& rect, const CHyprColor& color, CWindow& window) {
        if (!rect.overlaps(bounds))
            return;
        CRectPassElement::SRectData data;
        data.box = pixels(rect);
        data.color = color;
        data.round = radius(window, data.box, scale);
        data.roundingPower = window.presentation().roundingPower();
        pass.add(makeUnique<CRectPassElement>(data));
    };

    const auto outline = [&](const CBox& rect, const CHyprColor& edge, int width, CWindow& window) {
        if (!rect.overlaps(bounds))
            return;
        const auto box = pixels(rect);
        const auto inset = std::round(width * scale);
        if (std::min(box.w, box.h) <= inset * 2)
            return;
        CBorderPassElement::SBorderData data;
        data.box = box.copy().expand(-inset);
        data.grad1.reset(edge);
        data.borderSize = width;
        data.outerRound = radius(window, box, scale);
        data.round = std::max(0, data.outerRound - static_cast<int>(inset));
        data.roundingPower = window.presentation().roundingPower();
        pass.add(makeUnique<CBorderPassElement>(data));
    };

    const auto source = roles.at(gesture->address).window.lock();
    if (event.stage == RENDER_PRE_WINDOWS) {
        for (const auto& [address, projection] : projections) {
            if (projection.returning && !projection.box.moving())
                continue;
            if (const auto role = roles.find(address); role != roles.end()) {
                if (const auto window = role->second.window.lock())
                    draw(projection.box.frame(), {0.10F, 0.12F, 0.15F, 0.80F}, *window);
            }
        }
        return;
    }

    const auto border = [&](const CBox& rect, CWindow& window, bool focused, float alpha) {
        const auto width = effectiveBorderWidth(window);
        if (width <= 0 || !rect.copy().expand(width).overlaps(bounds))
            return;
        CBorderPassElement::SBorderData data;
        data.box = pixels(rect);
        if (data.box.empty())
            return;
        const auto rounding = window.presentation().rounding();
        const auto power = window.presentation().roundingPower();
        const auto correction = width * (std::numbers::sqrt2 - 1) * std::max(2.F - power, 0.F);
        data.round = std::clamp<double>(rounding * scale, 0, std::min(data.box.w, data.box.h) / 2);
        data.outerRound = std::clamp<double>((rounding + width - correction) * scale, 0,
                                             std::min(data.box.w, data.box.h) / 2 + std::ceil(width * scale));
        data.roundingPower = power;
        data.borderSize = width;
        data.grad1 = borderGradient(window, focused);
        data.a = alpha;
        pass.add(makeUnique<CBorderPassElement>(data));
    };
    const auto opacity = [](const PHLANIMVAR<float>& alpha) { return alpha ? std::clamp(alpha->value(), 0.0F, 1.0F) : 0.0F; };
    if (const auto alpha = opacity(vacancy.alpha); alpha > 0)
        draw(vacancy.box.frame(), {0.04F, 0.06F, 0.10F, 0.80F * alpha}, *source);
    else if (!gesture->card && gesture->button == BTN_LEFT && !hasDropDestination)
        draw(gesture->source, {0.04F, 0.06F, 0.10F, 0.72F * (1.F - sourceOpacity())}, *source);
    for (const auto& [address, projection] : projections) {
        if (projection.returning && !projection.box.moving())
            continue;
        if (const auto role = roles.find(address); role != roles.end()) {
            if (const auto window = role->second.window.lock())
                border(projection.box.frame(), *window, projection.focused, 1.F);
        }
    }
    const CHyprColor highlight{0.43F, 0.70F, 1.0F, 0.95F};
    for (const auto& [address, cue] : destinations) {
        if (const auto alpha = opacity(cue.alpha); alpha > 0) {
            const auto role = roles.find(address);
            const auto window = role == roles.end() ? source : role->second.window.lock();
            if (!window)
                continue;
            const auto box = cue.box.frame();
            draw(box, {0.19F, 0.43F, 0.78F, 0.23F * alpha}, *window);
            border(box, *window, cue.focused, alpha);
        }
    }
    if (const auto ghost = ghostBox()) {
        const auto alpha = opacity(ghostAlpha);
        draw(*ghost, {0.18F, 0.42F, 0.76F, 0.46F * alpha}, *source);
        outline(*ghost, highlight.modifyA(0.95F * alpha), 2, *source);
    }
}

void callPointerHandler(const PointerReport& entry) {
    using Kind = PointerReport::Kind;
    const bool motion = entry.kind == Kind::motion;
    callShelfCallback(motion ? "pointer_motion" : "pointer_button", [&](lua_State* lua) {
        lua_pushfstring(lua, "%p", reinterpret_cast<void*>(entry.address));
        if (!motion)
            lua_pushboolean(lua, entry.kind == Kind::press);
        lua_pushnumber(lua, entry.position.x);
        lua_pushnumber(lua, entry.position.y);
        lua_pushinteger(lua, entry.modifiers);
        if (!motion)
            lua_pushboolean(lua, entry.moved);
        lua_pushinteger(lua, entry.button);
        return motion ? 5 : 7;
    });
}

void dispatchPointerReport(const PointerReport& entry) {
    using Kind = PointerReport::Kind;
    struct ReleaseGeometry {
        PHLWINDOWREF window;
        CBox goal;
        CBox displayed;
    };
    std::vector<ReleaseGeometry> previous;
    const bool hasDestination = hasDropDestination;
    bool animating = false;
    if (entry.kind == Kind::release && entry.moved && entry.button == BTN_LEFT) {
        if (hasDestination) {
            animating = ghostSize && ghostSize->isBeingAnimated();
            if (const auto role = roles.find(entry.address); role != roles.end()) {
                if (const auto window = role->second.window.lock()) {
                    const auto goal = window->geometricBox(IGeometric::GEOMETRIC_GOAL);
                    previous.push_back({role->second.window, goal, ghostBox().value_or(goal)});
                }
            }
        }
        for (const auto& [address, projection] : projections) {
            const bool moving = projection.box.moving();
            if (address == entry.address || (!moving && (projection.returning || !hasDestination)))
                continue;
            if (const auto role = roles.find(address); role != roles.end()) {
                if (const auto window = role->second.window.lock()) {
                    animating |= moving;
                    previous.push_back({role->second.window, window->geometricBox(IGeometric::GEOMETRIC_GOAL),
                                        fitBox(projection.box.frame(), window->getWindowMainSurfaceBox())});
                }
            }
        }
    }

    callPointerHandler(entry);

    for (const auto& [ref, prior, displayed] : previous) {
        const auto window = ref.lock();
        if (!window || (hasDestination && window->geometricBox(IGeometric::GEOMETRIC_GOAL) == prior))
            continue;
        if (animating && !displayed.empty()) {
            const auto config = Config::animationTree()->getAnimationPropertyConfig("windowsMove");
            window->positionAnimation()->setConfig(config);
            window->sizeAnimation()->setConfig(config);
            if (window->positionAnimation()->enabled())
                window->positionAnimation()->setValue(displayed.pos());
            if (window->sizeAnimation()->enabled())
                window->sizeAnimation()->setValue(displayed.size());
        } else
            window->finishAnimation();
    }
    if (entry.kind == Kind::release && entry.moved) {
        clearDragVisuals();
        gesture.reset();
    }
}

void queueReport(PointerReport report) {
    if (report.kind == PointerReport::Kind::motion) {
        latestMotion = report;
    } else {
        if (latestMotion)
            reports.push_back(*std::exchange(latestMotion, std::nullopt));
        reports.push_back(report);
    }
    if (reportPending)
        return;

    reportPending = g_pEventLoopManager->doLaterLock([] {
        reportPending.reset();
        auto batch = std::exchange(reports, {});
        if (latestMotion)
            batch.push_back(*std::exchange(latestMotion, std::nullopt));
        for (const auto& entry : batch)
            dispatchPointerReport(entry);
    });
}

void trackMotion(const Vector2D& position) {
    cancelUnavailableGesture();
    if (!gesture || gesture->releasing || gesture->position == position)
        return;

    gesture->position = position;
    const auto delta = position - gesture->origin;
    if (!gesture->moved && delta.x * delta.x + delta.y * delta.y >= dragThreshold * dragThreshold) {
        gesture->moved = true;
        const auto& box = gesture->source;
        const bool left = gesture->origin.x < box.x + box.w / 2;
        const bool top = gesture->origin.y < box.y + box.h / 2;
        const char* cursor = gesture->button == BTN_LEFT ? "grabbing" :
            top ? (left ? "top_left_corner" : "top_right_corner") :
                  (left ? "bottom_left_corner" : "bottom_right_corner");
        Pointer::Cursor::overrideController->setOverride(cursor, Pointer::Cursor::CURSOR_OVERRIDE_DND);
        if (gesture->button == BTN_LEFT) {
            damageDraggedSource();
            startGhost();
        }
    }
    if (!gesture->moved || gesture->button != BTN_LEFT)
        return;

    damageGhost();
    queueReport({gesture->address, PointerReport::Kind::motion, position, 0, true, BTN_LEFT});
}

void beginGesture(CWindow& window, const Role& role, uint32_t button, const Vector2D& origin, unsigned modifiers, bool clientInitiated) {
    setCardHover(false);
    gesture = Gesture{addressOf(&window), origin, origin, window.getWindowMainSurfaceBox(), button, role.card, clientInitiated};
    if (role.card)
        Pointer::Cursor::overrideController->setOverride("grab", Pointer::Cursor::CURSOR_OVERRIDE_DND);
    queueReport({gesture->address, PointerReport::Kind::press, origin, modifiers, false, button});
}

using BeginDragTarget = void (*)(Layout::CLayoutManager*, SP<Layout::ITarget>, eMouseBindMode, std::optional<Layout::eRectCorner>, bool);
void beginDragTarget(Layout::CLayoutManager* layout, SP<Layout::ITarget> target, eMouseBindMode mode,
                     std::optional<Layout::eRectCorner> edge, bool exclusiveDeviceGrab) {
    if (Overview::visible())
        return;
    if (mode == MBIND_MOVE && exclusiveDeviceGrab && !edge && target) {
        const auto window = target->window();
        if (window && gesture && gesture->address == addressOf(window.get()))
            return;

        const auto role = getRole(window.get());
        if (role && !role->card && !gesture && clientPress && clientPress->window.lock() == window &&
            g_pInputManager->hasHeldButtons() && !layout->dragController()->target() && !g_pSessionLockManager->isSessionLocked() &&
            !(PROTO::inputCapture && PROTO::inputCapture->isCaptured()) && !(PROTO::data && PROTO::data->dndActive()) &&
            !window->m_ruleApplicator->noXdgDrags().valueOrDefault()) {
            const auto press = *std::exchange(clientPress, std::nullopt);
            beginGesture(*window, *role, BTN_LEFT, press.origin, press.modifiers, true);
            trackMotion(g_pInputManager->getMouseCoordsInternal());
            return;
        }
    }

    reinterpret_cast<BeginDragTarget>(beginDragHook->m_original)(layout, target, mode, edge, exclusiveDeviceGrab);
}

void pointerButton(const IPointer::SButtonEvent& event, Event::SCallbackInfo& info) {
    if (info.cancelled)
        return;
    if (Overview::routeButton(event, menuModifiers())) {
        info.cancelled = true;
        return;
    }
    const auto position = g_pInputManager->getMouseCoordsInternal();
    if (event.button == BTN_LEFT && event.state == WL_POINTER_BUTTON_STATE_RELEASED && stripResizeRelease) {
        stripResizeRelease = false;
        trackStripResize(position, true);
        g_pInputManager->refocusPointer();
        info.cancelled = true;
        return;
    }
    if (stripResize && event.state == WL_POINTER_BUTTON_STATE_PRESSED) {
        menuButtons.insert(event.button);
        info.cancelled = true;
        return;
    }
    if (menuPointer(event, position, info) || (event.button != BTN_LEFT && event.button != BTN_RIGHT))
        return;

    clientPress.reset();
    const auto modifiers = static_cast<unsigned>(g_pInputManager->getModsFromAllKBs());
    cancelUnavailableGesture();
    if (event.state == WL_POINTER_BUTTON_STATE_RELEASED && cancelledRelease == event.button) {
        info.cancelled = true;
        cancelledRelease.reset();
        return;
    }
    if (event.state == WL_POINTER_BUTTON_STATE_RELEASED && gesture && gesture->button == event.button) {
        trackMotion(position);
        // A title-bar press reached the client, so Hyprland must finish its implicit grab.
        info.cancelled |= !gesture->clientInitiated;
        queueReport({gesture->address, PointerReport::Kind::release, position, modifiers, gesture->moved, event.button});
        if (gesture->moved)
            gesture->releasing = true;
        else {
            clearDragVisuals();
            gesture.reset();
        }
        return;
    }
    if (event.state != WL_POINTER_BUTTON_STATE_PRESSED || info.cancelled || gesture ||
        g_pSessionLockManager->isSessionLocked() || (PROTO::inputCapture && PROTO::inputCapture->isCaptured()) ||
        (PROTO::data && PROTO::data->dndActive()))
        return;

    const auto layer = layerOwner(g_pSeatManager->m_state.pointerFocus.lock());
    if (layer && layer->m_layer >= ZWLR_LAYER_SHELL_V1_LAYER_TOP)
        return;

    auto window = Desktop::viewState()->hitTest().windowAt(position, Desktop::View::ALLOW_FLOATING);
    const bool super = (modifiers & static_cast<unsigned>(Input::HL_MODIFIER_META)) != 0;
    const auto monitor = monitorAt(position);
    const auto key = visibleStripKey(monitor);
    const auto strip = strips.find(key);
    if (strip != strips.end() && menuInputAvailable() && !(window && window->isFloating())) {
        const auto card = stripCardAt(strip->second, position);
        if (event.button == BTN_LEFT && !menuModifiers() && !g_pInputManager->hasHeldButtons() &&
            stripResizeHit(strip->second, position)) {
            const auto& edge = strip->second.edge;
            const auto& box = strip->second.box;
            const bool horizontal = horizontalStrip(edge);
            stripResize = StripResize{monitor, key, edge, position, horizontal ? box.h : box.w};
            stripResizeRelease = true;
            setHoverCursor(horizontal ? "ns-resize" : "ew-resize");
            g_pSeatManager->setPointerFocus(nullptr, {});
            info.cancelled = true;
            return;
        }
        if (event.button == BTN_RIGHT && !menuModifiers() && !g_pInputManager->hasHeldButtons() &&
            (card || strip->second.box.containsPoint(position))) {
            const auto members = card ? card->members : std::vector<ShelfMenu::Member>{};
            shelfMenu = ShelfMenu::Menu{monitor, key, members, position};
            menuButtons.insert(event.button);
            setCardHover(false);
            Pointer::Cursor::overrideController->setOverride("left_ptr", Pointer::Cursor::CURSOR_OVERRIDE_DND);
            g_pSeatManager->setPointerFocus(nullptr, {});
            layoutMenu(*shelfMenu, ShelfMenu::Page::main, false);
            info.cancelled = true;
            return;
        }
        if (event.button == BTN_LEFT && card &&
            (!window || !window->getWindowMainSurfaceBox().containsPoint(position) ||
             std::ranges::none_of(card->members, [&](const auto& member) { return member.address == addressOf(window.get()); }))) {
            window.reset();
            for (const auto& member : card->members) {
                const auto role = roles.find(member.address);
                const auto candidate = role != roles.end() ? role->second.window.lock() : PHLWINDOW{};
                if (const auto active = getRole(candidate.get()); active && active->card) {
                    if (!window || member.id == card->focus)
                        window = candidate;
                    if (member.id == card->focus)
                        break;
                }
            }
            if (window) {
                beginGesture(*window, *getRole(window.get()), event.button, position, modifiers, false);
                info.cancelled = true;
                return;
            }
        }
    }

    const auto role = getRole(window.get());
    if (layer || !role || !window->getWindowMainSurfaceBox().containsPoint(position))
        return;

    if (!role->card && !super && event.button == BTN_LEFT && !window->backend().isX11())
        clientPress = ClientPress{window->m_self, position, modifiers};
    if (role->card ? event.button != BTN_LEFT : !super || (event.button == BTN_RIGHT && !role->grouped))
        return;

    beginGesture(*window, *role, event.button, position, modifiers, false);
    info.cancelled = true;
}

uintptr_t readAddress(lua_State* lua, int index = 1) {
    std::string_view input = luaL_checkstring(lua, index);
    if (input.starts_with("0x"))
        input.remove_prefix(2);
    uintptr_t address = 0;
    const auto [end, error] = std::from_chars(input.data(), input.data() + input.size(), address, 16);
    if (error != std::errc{} || end != input.data() + input.size())
        luaL_argerror(lua, index, "expected a window address");
    return address;
}

PHLWINDOW findWindow(uintptr_t address) {
    if (const auto role = roles.find(address); role != roles.end()) {
        if (const auto window = role->second.window.lock())
            return window;
    }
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
        previews.erase(role->second.backend);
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
    if (old != roles.end() && old->second.card && old->second.previewSize == size && old->second.window.lock() == window) {
        lua_pushboolean(lua, backend != nullptr);
        return 1;
    }
    if (backend && (old == roles.end() || old->second.previewSize != size))
        scheduleConfigure(window);
    roles.insert_or_assign(address, Role{window->m_self, size, true, false, backend});
    if (backend)
        previews[backend] = address;
    lua_pushboolean(lua, backend != nullptr);
    return 1;
}

int luaStage(lua_State* lua) {
    const auto address = readAddress(lua);
    const bool grouped = lua_toboolean(lua, 2) != 0;
    if (const auto old = roles.find(address); old != roles.end() && !old->second.card && old->second.window.lock()) {
        old->second.grouped = grouped;
        return 0;
    }
    const auto window = findWindow(address);
    clearRole(address);
    if (window)
        roles.insert_or_assign(address, Role{window->m_self, std::nullopt, false, grouped, nullptr});
    return 0;
}

int luaClear(lua_State* lua) {
    setCardHover(false);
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

std::optional<CBox> readBox(lua_State* lua, int index) {
    std::array<double, 4> coordinates{};
    for (size_t offset = 0; offset < coordinates.size(); ++offset) {
        int numeric = 0;
        coordinates[offset] = lua_tonumberx(lua, index + offset, &numeric);
        if (!numeric || !std::isfinite(coordinates[offset]))
            return std::nullopt;
    }
    if (coordinates[2] <= 0 || coordinates[3] <= 0)
        return std::nullopt;
    return CBox{coordinates[0], coordinates[1], coordinates[2], coordinates[3]};
}

std::optional<CBox> readBoxTable(lua_State* lua, int index) {
    if (!lua_istable(lua, index))
        return std::nullopt;
    index = lua_absindex(lua, index);
    for (const auto* field : {"x", "y", "w", "h"})
        lua_getfield(lua, index, field);
    const auto box = readBox(lua, lua_gettop(lua) - 3);
    lua_pop(lua, 4);
    return box;
}

int setStrip(lua_State* lua) {
    const char* keyText = luaL_checkstring(lua, 1);
    const char* edgeText = luaL_optstring(lua, 2, nullptr);
    const std::string key = keyText;
    const auto previous = strips.find(key);
    const bool hintsHeld = cardShortcutsHeld() && key == visibleStripKey(Desktop::focusState()->monitor());
    if (hintsHeld && previous != strips.end())
        damageCardShortcuts(previous->second);
    if (!edgeText) {
        if (stripResize && stripResize->key == key) cancelStripResize();
        strips.erase(key);
        validateMenu();
        return 0;
    }

    const std::string edge = edgeText;
    const auto bounds = readBoxTable(lua, 3);
    if (!bounds || !lua_istable(lua, 4))
        return 0;

    ShelfMenu::Strip strip{edge, *bounds, {}, lua_toboolean(lua, 5) != 0};
    for (size_t index = 1, count = lua_rawlen(lua, 4); index <= count; ++index) {
        lua_rawgeti(lua, 4, index);
        if (const auto box = readBoxTable(lua, -1)) {
            ShelfMenu::Card card{*box, {}, {}};
            lua_getfield(lua, -1, "focus");
            if (const char* focus = lua_tostring(lua, -1))
                card.focus = focus;
            lua_pop(lua, 1);
            lua_getfield(lua, -1, "members");
            if (lua_istable(lua, -1)) {
                for (size_t member = 1, total = lua_rawlen(lua, -1); member <= total; ++member) {
                    lua_rawgeti(lua, -1, member);
                    if (lua_istable(lua, -1)) {
                        lua_getfield(lua, -1, "id");
                        lua_getfield(lua, -2, "address");
                        if (lua_isstring(lua, -2) && lua_isstring(lua, -1))
                            card.members.push_back({lua_tostring(lua, -2), readAddress(lua, -1)});
                        lua_pop(lua, 2);
                    }
                    lua_pop(lua, 1);
                }
            }
            lua_pop(lua, 1);
            if (!card.members.empty())
                strip.cards.push_back(std::move(card));
        }
        lua_pop(lua, 1);
    }
    if (shelfMenu && shelfMenu->key == key) {
        if (previous == strips.end() || previous->second.edge != strip.edge)
            dismissMenu();
    }
    if (hintsHeld)
        damageCardShortcuts(strip);
    strips.insert_or_assign(key, std::move(strip));
    validateMenu();
    return 0;
}

// Mirrors Hyprland's tiled WindowTarget placement without changing the real target.
std::optional<CBox> contentBox(const PHLWINDOW& window, const CBox& placement) {
    if (!window || !window->mapped() || window->isFloating() || !window->m_workspace ||
        Fullscreen::controller()->isFullscreen(window))
        return std::nullopt;
    const auto space = window->m_workspace->space();
    const auto target = window->windowTarget();
    if (!space || !space->algorithm() || !target)
        return std::nullopt;

    static const auto gapsIn = CConfigValue<Config::IComplexConfigValue>("general:gaps_in");
    static const auto aspectRatio = CConfigValue<Config::VEC2>("layout:single_window_aspect_ratio");
    static const auto ratioTolerance = CConfigValue<Config::FLOAT>("layout:single_window_aspect_ratio_tolerance");
    static const auto limitTiledSize = CConfigValue<Config::INTEGER>("misc:size_limits_tiled");

    const auto work = space->workArea();
    const auto rule = Config::workspaceRuleMgr()->getWorkspaceRuleFor(window->m_workspace);
    const auto gaps = rule && rule->m_gapsIn ? *rule->m_gapsIn : *static_cast<const Config::CCssGapData*>(gapsIn.ptr());
    const auto touching = [](double first, double second) { return std::abs(first - second) < 2; };
    const auto horizontalGap = [touching](double nodeEdge, double outputEdge, double opposite, double gap) {
        return touching(nodeEdge, outputEdge) ? 0.0 : touching(nodeEdge, opposite) ? gap * 2 : gap;
    };
    const Vector2D topLeft{
        horizontalGap(placement.x, work.x, work.x + work.w, gaps.m_left),
        touching(placement.y, work.y) ? 0.0 : double(gaps.m_top),
    };
    const Vector2D bottomRight{
        horizontalGap(placement.x + placement.w, work.x + work.w, work.x, gaps.m_right),
        touching(placement.y + placement.h, work.y + work.h) ? 0.0 : double(gaps.m_bottom),
    };

    Vector2D padding;
    const auto ratioSetting = *aspectRatio;
    if (ratioSetting.y != 0 && space->algorithm()->tiledTargets() <= 1 && work.h > 0) {
        const double ratio = ratioSetting.x / ratioSetting.y;
        if (ratio > work.w / work.h) {
            const auto excess = work.h - work.w / ratio;
            if (excess / 2 > *ratioTolerance * work.h)
                padding.y = excess;
        } else if (ratio < work.w / work.h) {
            const auto excess = work.w - work.h * ratio;
            if (excess / 2 > *ratioTolerance * work.w)
                padding.x = excess;
        }
    }

    const auto rounded = placement.copy().round();
    auto position = rounded.pos() + topLeft + padding / 2;
    auto size = rounded.size() - topLeft - bottomRight - padding;
    if (target->isPseudo()) {
        const auto pseudo = target->pseudoSize();
        float shrink = 1.F;
        if (pseudo.x > size.x)
            shrink = size.x / pseudo.x;
        if (pseudo.y * shrink > size.y)
            shrink = size.y / pseudo.y;
        const auto fit = pseudo * shrink;
        position += (size - fit) / 2;
        size = fit;
    }

    const auto reserved = window->getFullWindowReservedArea();
    position += reserved.topLeft;
    size -= reserved.topLeft + reserved.bottomRight;

    if (*limitTiledSize) {
        const auto minimum = window->m_ruleApplicator->minSize().valueOr(Vector2D{MIN_WINDOW_SIZE, MIN_WINDOW_SIZE});
        const auto maximum = window->m_ruleApplicator->maxSize().valueOr(Vector2D{INFINITY, INFINITY});
        const auto limited = size.clamp(minimum, maximum);
        position += (size - limited) / 2;
        size = limited;
        const auto limit = work.pos() + work.size() - size;
        position.x = std::clamp(position.x, work.x, std::max(work.x, limit.x));
        position.y = std::clamp(position.y, work.y, std::max(work.y, limit.y));
    }

    return CBox{position, size}.round();
}

int luaContentBox(lua_State* lua) {
    const auto window = findWindow(readAddress(lua));
    const auto box = readBox(lua, 2);
    const auto content = box ? contentBox(window, *box) : std::nullopt;
    if (!content) {
        lua_pushnil(lua);
        lua_pushboolean(lua, false);
        return 2;
    }

    lua_createtable(lua, 0, 4);
    for (const auto& [key, value] : {std::pair{"x", content->x}, {"y", content->y}, {"w", content->w}, {"h", content->h}}) {
        lua_pushnumber(lua, value);
        lua_setfield(lua, -2, key);
    }
    lua_pushboolean(lua, dynamic_cast<CWaylandBackend*>(&window->backend()) && !window->backend().parent());
    return 2;
}

void setOverlay(Cue& cue, const std::optional<CBox>& box, bool resizeIn) {
    if (box == cue.destination)
        return;

    const bool newAppearance = !cue.alpha || (!cue.destination && cue.alpha->value() <= 0);
    cue.destination = box;
    if (box && newAppearance) {
        auto initial = *box;
        if (resizeIn) {
            const auto target = box->size();
            const auto scale = gesture->card ? 0.35 : 1.42;
            const auto start = target * scale;
            initial = CBox{box->pos() + (target - start) / 2, start};
        }
        cue.box.reset(initial);
        Animation::mgr()->createAnimation(0.F, cue.alpha, Config::animationTree()->getAnimationPropertyConfig("fadeIn"), AVARDAMAGE_NONE);
        cue.alpha->setUpdateCallback([cuePointer = &cue](auto) { damageCue(*cuePointer); });
    }
    if (cue.alpha) {
        const auto config = Config::animationTree()->getAnimationPropertyConfig(box ? "fadeIn" : "fadeOut");
        cue.alpha->setConfig(config);
        if (box)
            cue.box.moveTo(*box);
        moveAnimation(cue.alpha, box ? 1.0F : 0.0F);
        damageCue(cue);
    }
    if (gesture && !gesture->card && gesture->button == BTN_LEFT)
        damage(gesture->source);
}

struct RequestedPlacement {
    CBox box;
    bool focused;
};

std::unordered_map<uintptr_t, RequestedPlacement> readPlacements(lua_State* lua) {
    std::unordered_map<uintptr_t, RequestedPlacement> requested;
    const auto count = lua_rawlen(lua, 1);
    for (size_t index = 1; index <= count; ++index) {
        lua_rawgeti(lua, 1, index);
        if (lua_istable(lua, -1)) {
            const auto start = lua_gettop(lua) + 1;
            for (int field = 1; field <= 6; ++field)
                lua_rawgeti(lua, start - 1, field);
            const auto box = readBox(lua, start + 1);
            if (box && lua_isstring(lua, start)) {
                const auto address = readAddress(lua, start);
                if (roles.contains(address))
                    requested.insert_or_assign(address, RequestedPlacement{*box, lua_toboolean(lua, start + 5) != 0});
            }
            lua_pop(lua, 6);
        }
        lua_pop(lua, 1);
    }
    return requested;
}

void setDestinations(const std::unordered_map<uintptr_t, RequestedPlacement>& requested) {
    hasDropDestination = !requested.empty();
    for (auto& [address, cue] : destinations) {
        if (!requested.contains(address))
            setOverlay(cue, std::nullopt, false);
    }
    for (const auto& [address, placement] : requested) {
        const auto window = findWindow(address);
        if (!window)
            continue;
        auto& cue = destinations[address];
        cue.focused = placement.focused;
        cue.box.damagePadding = std::max(cue.box.damagePadding, effectiveBorderWidth(*window));
        setOverlay(cue, placement.box, true);
        damageCue(cue);
    }
}

int luaPreview(lua_State* lua) {
    if (!gesture || !gesture->moved)
        return 0;
    const auto box = readBox(lua, 1);
    const auto address = lua_isstring(lua, 5) ? readAddress(lua, 5) : gesture->address;
    if (box)
        setDestinations({{address, {*box, lua_toboolean(lua, 6) != 0}}});
    else
        setDestinations({});
    return 0;
}

int luaPreviewBoxes(lua_State* lua) {
    luaL_checktype(lua, 1, LUA_TTABLE);
    if (gesture && gesture->moved)
        setDestinations(readPlacements(lua));
    return 0;
}

int luaVacancy(lua_State* lua) {
    if (gesture && gesture->moved)
        setOverlay(vacancy, readBox(lua, 1), false);
    return 0;
}

int luaProject(lua_State* lua) {
    luaL_checktype(lua, 1, LUA_TTABLE);
    if (!gesture || !gesture->moved)
        return 0;

    const auto requested = readPlacements(lua);
    damageProjections();
    for (auto& [address, projected] : projections) {
        if (projected.returning || requested.contains(address))
            continue;
        if (const auto role = roles.find(address); role != roles.end()) {
            if (const auto window = role->second.window.lock()) {
                projected.returning = true;
                projected.focused = Desktop::focusState()->window() == window;
                projected.box.moveTo(window->geometricBox(IGeometric::GEOMETRIC_GOAL));
            }
        }
    }
    for (const auto& [address, placement] : requested) {
        const auto window = roles.at(address).window.lock();
        if (!window)
            continue;
        auto [entry, inserted] = projections.try_emplace(address);
        auto& projected = entry->second;
        if (inserted || (projected.returning && !projected.box.moving()))
            projected.box.reset(window->getWindowMainSurfaceBox());
        projected.returning = false;
        projected.focused = placement.focused;
        projected.box.damagePadding = std::max(projected.box.damagePadding, effectiveBorderWidth(*window));
        projected.box.moveTo(placement.box);
    }
    damageProjections();
    return 0;
}

constexpr char modelChunk[] = {
#embed "../shelf/model.lua"
};
constexpr char profilesChunk[] = {
#embed "../shelf/profiles.lua"
};

constexpr char layoutChunk[] = {
#embed "../hyprshelf.lua"
};
[[gnu::used]] constexpr char license[] = {
#embed "../LICENSE"
    , 0
};
[[gnu::used]] constexpr char notices[] = {
#embed "../THIRD_PARTY_NOTICES.md"
    , 0
};

int shelfAction(lua_State* lua, const char* action, int arguments = 0) {
    luaL_getsubtable(lua, LUA_REGISTRYINDEX, LUA_LOADED_TABLE);
    lua_getfield(lua, -1, "hyprshelf");
    if (!lua_istable(lua, -1)) {
        lua_pop(lua, 1);
        if (luaL_loadbufferx(lua, layoutChunk, sizeof(layoutChunk), "@hyprshelf.lua", "t") != LUA_OK ||
            luaL_loadbufferx(lua, modelChunk, sizeof(modelChunk), "@shelf/model.lua", "t") != LUA_OK)
            return lua_error(lua);
        lua_call(lua, 0, 1);
        if (luaL_loadbufferx(lua, profilesChunk, sizeof(profilesChunk), "@shelf/profiles.lua", "t") != LUA_OK)
            return lua_error(lua);
        lua_call(lua, 0, 1);
        lua_call(lua, 2, 1);
    }
    if (!action)
        return 0;
    lua_getfield(lua, -1, action);
    for (int i = 1; i <= arguments; ++i)
        lua_pushvalue(lua, i);
    lua_call(lua, arguments, 1);
    return 1;
}

UP<SEventLoopDoLaterLock> initializePending;
CHyprSignalListener initializeAfterReload;

void scheduleInitialization() {
    if (initializePending)
        return;
    initializePending = g_pEventLoopManager->doLaterLock([] {
        initializePending.reset();
        ShelfLabels::warm();
        const auto manager = Config::Lua::mgr();
        if (!manager)
            return;
        auto& caller = manager->caller();
        auto* lua = caller.state();
        if (!lua)
            return;
        const int base = lua_gettop(lua);
        lua_pushcfunction(lua, [](lua_State* state) { return shelfAction(state, nullptr); });
        (void)caller.callPushed(0, Config::Lua::CLuaCaller::LUA_TIMEOUT_EVENT_CALLBACK_MS, "hyprshelf initialization");
        lua_settop(lua, base);
    });
}

constexpr std::pair<const char*, PLUGIN_LUA_FN> luaBindings[]{
    {"overview", [](lua_State*) {
        if (Overview::visible()) {
            Overview::dismiss();
            g_pInputManager->refocusPointer();
        } else if (const auto monitor = Desktop::focusState()->monitor(); monitor && menuInputAvailable() && !gesture && !stripResize) {
            dismissMenu();
            setHoverCursor("");
            Overview::open(monitor);
            g_pSeatManager->setPointerFocus(nullptr, {});
        }
        return 0;
    }},
    {"toggle", [](lua_State* lua) { return shelfAction(lua, "toggle"); }},
    {"join", [](lua_State* lua) { return shelfAction(lua, "join"); }},
    {"split", [](lua_State* lua) { return shelfAction(lua, "split"); }},
    {"shelve", [](lua_State* lua) { return shelfAction(lua, "shelve"); }},
    {"undo", [](lua_State* lua) { return shelfAction(lua, "undo"); }},
    {"activate", [](lua_State* lua) { return shelfAction(lua, "activate", lua_gettop(lua) > 0); }},
    {"set", luaSet},
    {"stage", luaStage},
    {"clear", luaClear},
    {"loaded", luaLoaded},
    {"save_edge", saveStripEdge},
    {"save_strip_preference", saveStripPreference},
    {"position", [](lua_State* lua) { return shelfAction(lua, "position", lua_gettop(lua) > 0); }},
    {"strip_size", [](lua_State* lua) { return shelfAction(lua, "strip_size", lua_gettop(lua) > 0); }},
    {"collapse_empty", [](lua_State* lua) { return shelfAction(lua, "collapse_empty", lua_gettop(lua) > 0); }},
    {"save_profile_state", saveProfileState},
    {"profile", [](lua_State* lua) { return shelfAction(lua, "profile", lua_gettop(lua) > 0); }},
    {"show", [](lua_State* lua) { return shelfAction(lua, "show", lua_gettop(lua) > 0); }},
    {"refresh_window", [](lua_State* lua) {
        if (const auto window = findWindow(readAddress(lua)); window && window->m_workspace)
            if (const auto space = window->m_workspace->space())
                space->recalculate();
        return 0;
    }},
    {"labels", ShelfLabels::set},
    {"strip", setStrip},
    {"work_area", [](lua_State* lua) {
        const char* key = luaL_optstring(lua, 1, nullptr);
        PHLWORKSPACE workspace;
        if (key) {
            for (const auto& ref : State::Workspace::state()->workspaces()) {
                if (const auto candidate = ref.lock(); candidate && workspaceKey(candidate) == std::string_view{key}) {
                    workspace = candidate;
                    break;
                }
            }
        } else {
            workspace = visibleWorkspace(Desktop::focusState()->monitor());
        }
        if (!workspace || !workspace->space())
            return 0;
        const auto box = workspace->space()->workArea();
        lua_createtable(lua, 0, 4);
        for (const auto& [key, value] : {std::pair{"x", box.x}, {"y", box.y}, {"w", box.w}, {"h", box.h}}) {
            lua_pushnumber(lua, value);
            lua_setfield(lua, -2, key);
        }
        return 1;
    }},
    {"parent", luaParent},
    {"focus_stage", luaFocusStage},
    {"content_box", luaContentBox},
    {"preview", luaPreview},
    {"preview_boxes", luaPreviewBoxes},
    {"vacancy", luaVacancy},
    {"project", luaProject},
};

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
    HookSpec{"opaqueRegion", "CSurfacePassElement::opaqueRegion(", reinterpret_cast<void*>(&opaqueRegion), &opaqueHook},
    HookSpec{"renderWindow", "IHyprRenderer::renderWindow(", reinterpret_cast<void*>(&renderWindow), &renderWindowHook},
    HookSpec{"damageSurface", "IHyprRenderer::damageSurface(", reinterpret_cast<void*>(&damageSurface), &damageHook},
    HookSpec{"setPointerFocus", "CSeatManager::setPointerFocus(", reinterpret_cast<void*>(&setPointerFocus), &pointerFocusHook},
    HookSpec{"sendPointerMotion", "CSeatManager::sendPointerMotion(", reinterpret_cast<void*>(&sendPointerMotion), &pointerMotionHook},
    HookSpec{"onKeyboardMod", "CInputManager::onKeyboardMod(", reinterpret_cast<void*>(&keyboardMod), &keyboardModHook},
    HookSpec{"beginDragTarget", "CLayoutManager::beginDragTarget(", reinterpret_cast<void*>(&beginDragTarget), &beginDragHook},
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

void Overview::toggleShelf(const PHLMONITOR& monitor) {
    callShelfCallback("toggle", [&](lua_State* lua) {
        Config::Lua::Objects::CLuaMonitor::push(lua, monitor);
        return 1;
    });
}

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

    for (size_t index = 0; index < std::size(luaBindings); ++index) {
        const auto& [name, function] = luaBindings[index];
        if (!HyprlandAPI::addLuaFunction(handle, "hyprshelf", name, function)) {
            while (index > 0)
                HyprlandAPI::removeLuaFunction(handle, "hyprshelf", luaBindings[--index].first);
            removeHooks();
            throw std::runtime_error(std::string{"hyprshelf: could not register Lua callback "} + name);
        }
    }

    buttons = Event::bus()->m_events.input.mouse.button.listen(pointerButton);
    motion = Event::bus()->m_events.input.mouse.move.listen([](const Vector2D& position, Event::SCallbackInfo& info) {
        if (Overview::visible()) {
            Overview::motion(position);
            info.cancelled = true;
            return;
        }
        validateMenu();
        if (shelfMenu && monitorAt(position) != shelfMenu->monitor.lock())
            dismissMenu();
        if (!info.cancelled && trackStripResize(position))
            info.cancelled = true;
        else if (shelfMenu && !info.cancelled) {
            hoverMenu(position);
            info.cancelled = true;
        } else if (!info.cancelled)
            trackMotion(position);
    });
    menuKey = Event::bus()->m_events.input.keyboard.key.listen(menuKeyboard);
    menuAxis = Event::bus()->m_events.input.mouse.axis.listen([](const IPointer::SAxisEvent& event, Event::SCallbackInfo& info) {
        if (!info.cancelled && Overview::routeAxis(event)) {
            info.cancelled = true;
            return;
        }
        validateMenu();
        info.cancelled |= shelfMenu.has_value() || stripResize.has_value();
    });
    menuMonitorRemoved = Event::bus()->m_events.monitor.preRemoved.listen([](PHLMONITOR monitor) {
        Overview::dismiss();
        if (stripResize && stripResize->monitor.lock() == monitor)
            cancelStripResize();
        if (shelfMenu && shelfMenu->monitor.lock() == monitor)
            dismissMenu();
    });
    menuMonitorLayout = Event::bus()->m_events.monitor.layoutChanged.listen([] {
        Overview::dismiss();
        dismissMenu();
        cancelStripResize();
    });
    menuMonitorFocused = Event::bus()->m_events.monitor.focused.listen([](PHLMONITOR monitor) {
        if (cardShortcutsHeld()) {
            for (const auto& [key, strip] : strips)
                damageCardShortcuts(strip);
        }
        if (shelfMenu && shelfMenu->monitor.lock() != monitor)
            dismissMenu();
    });
    menuWorkspaceMove = Event::bus()->m_events.workspace.moveToMonitor.listen([](PHLWORKSPACE, PHLMONITOR) { validateMenu(); });
    overviewOpen = Event::bus()->m_events.window.open.listen([](PHLWINDOW) { Overview::invalidate(); });
    overviewMove = Event::bus()->m_events.window.moveToWorkspace.listen([](PHLWINDOW, PHLWORKSPACE) { Overview::invalidate(); });
    labelTitle = Event::bus()->m_events.window.title.listen([](PHLWINDOW window) {
        ShelfLabels::invalidate(window);
        Overview::invalidate();
    });
    labelClass = Event::bus()->m_events.window.class_.listen(ShelfLabels::invalidate);
    closeWindow = Event::bus()->m_events.window.close.listen([](PHLWINDOW window) {
        Overview::forget(window);
        ShelfLabels::invalidate(window);
        const auto address = addressOf(window.get());
        if (shelfMenu && std::ranges::any_of(shelfMenu->members, [&](const auto& member) { return member.address == address; }))
            dismissMenu();
        if (clientPress && clientPress->window.lock() == window)
            clientPress.reset();
        if (gesture && gesture->address == address)
            cancelGesture();
        clearRole(address);
    });
    renderStage = Event::bus()->m_events.render.stage.listen([](const Event::SRenderStageEvent& event) {
        ShelfLabels::render(event);
        drawCardShortcuts(event);
        drawDragVisuals(event);
        drawMenu(event);
        Overview::render(event);
    });
    configReload = Event::bus()->m_events.config.preReload.listen([] {
        Overview::dismiss();
        dismissMenu();
        if (cardShortcutsHeld())
            damageFocusedShortcuts();
        cancelStripResize();
        strips.clear();
        ShelfLabels::clear();
        cancelGesture();
    });
    lockScreen = g_pSessionLockManager->m_events.lock.listen([] {
        Overview::dismiss();
        dismissMenu();
        cancelStripResize();
        cancelGesture();
    });
    workspaceChanged = Event::bus()->m_events.workspace.active.listen([](PHLWORKSPACE) { workspaceVisibilityChanged(); });
    specialChanged = Event::bus()->m_events.workspace.specialActive.listen([](PHLWORKSPACE, PHLMONITOR) { workspaceVisibilityChanged(); });
    initializeAfterReload = Event::bus()->m_events.config.reloaded.listen(scheduleInitialization);
    scheduleInitialization();
    return {"hyprshelf", "Full-size Wayland previews for HyprShelf", "izantech", "0.2.0"};
}

APICALL EXPORT void PLUGIN_EXIT() {
    Overview::dismiss();
    overviewOpen.reset();
    overviewMove.reset();
    initializeAfterReload.reset();
    initializePending.reset();
    buttons.reset();
    motion.reset();
    closeWindow.reset();
    labelTitle.reset();
    labelClass.reset();
    renderStage.reset();
    configReload.reset();
    lockScreen.reset();
    workspaceChanged.reset();
    specialChanged.reset();
    menuKey.reset();
    menuAxis.reset();
    menuMonitorRemoved.reset();
    menuMonitorLayout.reset();
    menuMonitorFocused.reset();
    menuWorkspaceMove.reset();
    dismissMenu();
    if (cardShortcutsHeld())
        damageFocusedShortcuts();
    cancelStripResize();
    setHoverCursor("");
    strips.clear();
    ShelfLabels::clear();
    cancelGesture();
    configurePending.reset();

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

    for (const auto& [name, _] : luaBindings)
        HyprlandAPI::removeLuaFunction(handle, "hyprshelf", name);
}

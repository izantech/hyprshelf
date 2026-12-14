#pragma once

#include <hyprland/src/desktop/DesktopTypes.hpp>
#include <hyprland/src/devices/IPointer.hpp>
#include <hyprland/src/helpers/math/Math.hpp>
#include <span>
#include <string>
#include <vector>

namespace Event { struct SRenderStageEvent; }

namespace Overview {
constexpr bool canAddSpace(size_t count) { return count < 9; }

enum class Kind { Background, Shelf, Space, Add, Aux, Remove, Window, Pin, Close };
struct Target {
    Kind kind = Kind::Background;
    uintptr_t id = 0;
    bool operator==(const Target&) const = default;
};
struct Space {
    uintptr_t id;
    std::string name;
    int count;
};
struct Scene {
    std::vector<Space> spaces;
    uintptr_t active = 0;
    bool aux = false;
    bool shelf = false;
    int auxCount = 0;
    std::vector<PHLWINDOW> windows;

    PHLWINDOW window(uintptr_t address) const;
};
struct Tile {
    Target target;
    CBox box;
    CBox close;
    CBox pin;
    CBox preview;
    CBox cell;
};
struct Frame {
    Scene scene;
    std::vector<Tile> tiles;
    Target hover;
    Target drag;
    Vector2D pointer;
    Vector2D origin;

    std::span<const Tile> spaceTiles() const { return std::span{tiles}.subspan(1, scene.spaces.size()); }
    std::span<const Tile> windowTiles() const { return std::span{tiles}.last(scene.windows.size()); }
};
Scene snapshot(PHLMONITOR monitor);
void activate(PHLMONITOR monitor, Target target, const Scene& scene);
void relocate(PHLMONITOR monitor, PHLWINDOW window, Target destination);
void reorder(PHLMONITOR monitor, uintptr_t source, uintptr_t destination);
void layout(Frame& frame, Vector2D size);
void draw(const Event::SRenderStageEvent& event, const Frame& frame);

void toggleShelf(const PHLMONITOR& monitor);
bool visible();
void open(PHLMONITOR monitor);
void dismiss();
void invalidate();
void render(const Event::SRenderStageEvent& event);
void damageWindow(const PHLWINDOW& window);
bool routeButton(const IPointer::SButtonEvent& event, unsigned modifiers);
bool routeAxis(const IPointer::SAxisEvent& event);
void motion(Vector2D position);
bool key(uint32_t symbol, unsigned modifiers);
void forget(const PHLWINDOW& window);
}

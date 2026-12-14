#pragma once

#include <hyprland/src/desktop/DesktopTypes.hpp>
#include <hyprland/src/helpers/Color.hpp>
#include <hyprland/src/helpers/math/Math.hpp>

#include <string>

struct lua_State;

namespace Event {
    struct SRenderStageEvent;
}

namespace ShelfLabels {
    int set(lua_State* lua);
    void warm();
    void clear();
    void clearProjection();
    void invalidate(const PHLWINDOW& window);
    void render(const Event::SRenderStageEvent& event);

    std::string displayName(const PHLWINDOW& window);
    bool drawIcon(const Event::SRenderStageEvent& event, const PHLWINDOW& window, const CBox& pixelBox);
    void drawText(const Event::SRenderStageEvent& event, const CBox& pixelBox, const std::string& text,
                  const CHyprColor& color, double logicalSize, bool bold = false, bool centered = false);
}

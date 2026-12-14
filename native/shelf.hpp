#pragma once

#include <hyprland/src/desktop/DesktopTypes.hpp>

namespace Event { struct SRenderStageEvent; }
namespace Render { class CRenderPass; }

namespace Shelf {
inline uintptr_t addressOf(const Desktop::View::CWindow* window) {
    return reinterpret_cast<uintptr_t>(window);
}

bool enabled(const PHLWORKSPACE& workspace);
Render::CRenderPass& renderPass(const Event::SRenderStageEvent& event);
}

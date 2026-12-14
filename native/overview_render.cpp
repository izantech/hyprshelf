#include "overview.hpp"
#include "labels.hpp"
#include "shelf.hpp"

#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/event/EventBus.hpp>
#include <hyprland/src/managers/fullscreen/FullscreenController.hpp>
#include <hyprland/src/output/Monitor.hpp>
#include <hyprland/src/protocols/core/Compositor.hpp>
#include <hyprland/src/render/Context.hpp>
#include <hyprland/src/render/Renderer.hpp>
#include <hyprland/src/render/SurfaceBufferUse.hpp>
#include <hyprland/src/render/pass/RectPassElement.hpp>
#include <hyprland/src/render/pass/TexPassElement.hpp>

#include <algorithm>
#include <cmath>
#include <format>

namespace Overview {
namespace {
constexpr double barTop = 28, barHeight = 100, gridTop = barTop + barHeight + 36;

void layoutBar(Frame& frame, double width) {
    const auto count = frame.scene.spaces.size();
    constexpr double actionWidth = 132, gap = 16, separation = 40;
    const bool add = canAddSpace(count);
    const auto fixed = actionWidth * (2 + add) + 2 * separation + gap * (double(count) - 1 + add);
    const auto available = width - std::min(120.0, width * 0.1);
    const double card = std::clamp((available - fixed) / std::max<size_t>(1, count), 120.0, 210.0);
    const auto natural = fixed + count * card;
    const auto scale = std::min(1.0, available / natural);
    double x = (width - natural * scale) / 2;
    const auto append = [&](Target target, double w, double spacing) {
        Tile tile{.target = target, .box = {x, barTop, w * scale, barHeight}};
        if (target.kind == Kind::Space && count > 1 && tile.box.w >= 32)
            tile.close = {x + tile.box.w - 26, barTop + 6, 20, 20};
        frame.tiles.push_back(tile);
        x += (w + spacing) * scale;
    };
    append({Kind::Shelf}, actionWidth, separation);
    for (const auto& space : frame.scene.spaces)
        append({Kind::Space, space.id}, card, gap);
    if (add)
        append({Kind::Add}, actionWidth, gap);
    x += (separation - gap) * scale;
    append({Kind::Aux}, actionWidth, 0);
}

int columns(int n) {
    if (n <= 3) return n;
    if (n == 4) return 2;
    if (n <= 6) return 3;
    return n <= 16 ? 4 : 5;
}

void layoutWindows(Frame& frame, Vector2D size) {
    const int n = frame.scene.windows.size();
    if (!n || size.y <= gridTop)
        return;
    const int cols = columns(n), rows = (n + cols - 1) / cols;
    const double width = size.x - std::min(120.0, size.x * 0.1);
    const double height = size.y - gridTop - std::min(40.0, (size.y - gridTop) / 8);
    const double gap = std::min({24.0, width / (4 * cols), height / (4 * rows)});
    const double w = (width + gap) / cols - gap, h = (height + gap) / rows - gap;
    const double header = std::min(38.0, h * 0.45), pad = std::min({8.0, w / 8, h / 8});
    for (int i = 0; i < n; ++i) {
        const auto& window = frame.scene.windows[i];
        const auto root = window->backend().surface();
        auto src = root ? root->m_current.size : Vector2D{};
        if (src.x <= 0 || src.y <= 0)
            src = {16, 9};
        const auto preview = src * std::min((w - 2 * pad) / src.x, (h - header - 2 * pad) / src.y);
        const auto rowCount = std::min(cols, n - i / cols * cols);
        const auto cx = size.x / 2 + (i % cols - (rowCount - 1) / 2.0) * (w + gap);
        const auto cy = gridTop + (i / cols) * (h + gap) + h / 2;
        const double cw = std::min(w, std::max(180.0, preview.x + 2 * pad));
        const double ch = preview.y + header + pad;
        Tile tile{.target = {Kind::Window, Shelf::addressOf(window.get())},
                  .box = {cx - cw / 2, cy - ch / 2, cw, ch}};
        tile.cell = {cx - w / 2, cy - h / 2, w, h};
        tile.preview = CBox{{cx - preview.x / 2, tile.box.y + header}, preview};
        if (cw >= 60 && header >= 24) {
            tile.close = {cx + cw / 2 - 28, tile.box.y + header / 2 - 10, 20, 20};
            if (window->isFloating() && !Fullscreen::controller()->isFullscreen(window))
                tile.pin = tile.close.copy().translate({-26, 0});
        }
        frame.tiles.push_back(tile);
    }
}

struct Painter {
    const Event::SRenderStageEvent& event;
    Render::CRenderPass& pass;
    double scale;

    CBox pixels(CBox box) const {
        return box.scale(scale).round();
    }

    void rect(const CBox& box, uint32_t color, double radius, bool blur = false) const {
        if (box.empty())
            return;
        CRectPassElement::SRectData data;
        data.box = pixels(box);
        data.color = CHyprColor{color};
        data.round = std::round(scale * std::min({radius, box.w / 2, box.h / 2}));
        data.blur = blur;
        pass.add(makeUnique<CRectPassElement>(data));
    }

    void text(const CBox& box, const std::string& value, uint32_t color, double size, bool bold = false, bool center = true) const {
        if (!box.empty())
            ShelfLabels::drawText(event, pixels(box), value, CHyprColor{color}, size, bold, center);
    }

    void card(const CBox& box, uint32_t fill, uint32_t border, bool accented) const {
        const double inset = accented ? 2 : 1 / scale;
        rect(box, border, 9);
        rect(box.copy().expand(-inset), fill, 9 - inset);
    }

    void closeButton(const CBox& box, bool hot) const {
        rect(box, hot ? 0xffe8555a : 0xff3a3a44, 10);
        text(box, "×", 0xffffffff, 16);
    }

    void preview(const PHLWINDOW& window, const CBox& box, float alpha = 1.F) const {
        const auto root = window->backend().surface();
        if (!root || root->m_current.size.x <= 0 || root->m_current.size.y <= 0 || box.empty())
            return;
        const double ratio = box.w / root->m_current.size.x;
        root->breadthfirst([&](SP<CWLSurfaceResource> surface, const Vector2D& offset, void*) {
            const auto& state = surface->m_current;
            if (!surface->m_mapped || !state.texture || !state.texture->ok() || state.size.x <= 0 || state.size.y <= 0)
                return;
            CBox dest{box.pos() + offset * ratio, state.size * ratio};
            CTexPassElement::SRenderData data;
            data.clipBox = pixels(dest.copy().intersection(box));
            if (data.clipBox.empty())
                return;
            if (state.viewport.hasSource) {
                const auto& source = state.viewport.source;
                if (source.empty())
                    return;
                const auto factor = dest.size() / source.size();
                const auto buffer = state.bufferSize;
                const auto transformed = state.transform % 2 ? Vector2D{buffer.y, buffer.x} : buffer;
                dest = CBox{dest.pos() - source.pos() * factor, transformed / state.scale * factor};
            }
            if (state.buffer && !state.buffer->isSynchronous())
                Render::addSurfaceBufferUse(event.context->get().m_usedAsyncBuffers, surface, state.buffer);
            data.tex = state.texture;
            data.surface = surface;
            data.box = pixels(dest);
            data.a = alpha;
            pass.add(makeUnique<CTexPassElement>(std::move(data)));
        }, nullptr);
    }
};

void drawBar(const Painter& paint, const Frame& frame) {
    const auto& scene = frame.scene;
    const auto spaceIndex = [&](Target target) -> int {
        if (target.kind != Kind::Space)
            return -1;
        const auto it = std::ranges::find(scene.spaces, target.id, &Space::id);
        return it == scene.spaces.end() ? -1 : it - scene.spaces.begin();
    };
    const int source = spaceIndex(frame.drag), destination = spaceIndex(frame.hover);
    const auto tiles = frame.spaceTiles();
    const auto caption = [&](const CBox& box, const std::string& title, int count, bool active, uint32_t ink, uint32_t muted) {
        const auto subtitle = box.w < 82 ? std::to_string(count) :
            std::format("{}{} window{}", active && box.w >= 150 ? "Active • " : "", count, count == 1 ? "" : "s");
        paint.text({box.x + 4, box.y + 18, box.w - 8, 30}, title, ink, 15, true);
        paint.text({box.x + 4, box.y + 52, box.w - 8, 34}, subtitle, muted, 13);
    };
    const auto drawSpace = [&](int index, const CBox& box, int position, bool lifted) {
        const auto& tile = tiles[index];
        const auto& space = scene.spaces[index];
        const bool active = !scene.aux && space.id == scene.active;
        const bool hover = source < 0 && (frame.hover == tile.target || frame.hover == Target{Kind::Remove, space.id});
        const bool drop = hover && frame.drag.kind == Kind::Window;
        const bool lit = active || lifted;
        const auto fill = lit ? 0xff282a40 : hover ? 0xff2c2c36 : 0xff1f1f24;
        const auto edge = lit ? 0xff818cf8 : hover ? 0xff484858 : 0xff383842;
        paint.card(box, fill, drop ? 0xff34d399 : edge, lit || drop);
        const auto number = std::to_string(position + 1);
        const auto title = space.name.find_first_not_of("0123456789") != std::string::npos ?
            number + " · " + space.name : box.w < 85 ? number : "Space " + number;
        caption(box, title, space.count, active, 0xffffffff, active ? 0xffc7d2fe : 0xffa4a4b0);
        if (hover && !drop && !tile.close.empty())
            paint.closeButton(tile.close, frame.hover.kind == Kind::Remove);
    };
    for (int i = 0; i < int(scene.spaces.size()); ++i) {
        int position = i;
        if (source >= 0 && destination >= 0) {
            if (i == source) {
                paint.card(tiles[destination].box, 0xff16161c, 0xff383842, false);
                continue;
            }
            if (source < i && i <= destination) --position;
            if (destination <= i && i < source) ++position;
        }
        drawSpace(i, tiles[position].box, position, false);
    }
    for (const auto& tile : frame.tiles) {
        const auto& box = tile.box;
        if (tile.target.kind == Kind::Aux) {
            const bool hover = frame.hover == tile.target;
            const bool drop = hover && frame.drag.kind == Kind::Window;
            const auto fill = scene.aux ? 0xff362c16 : hover ? 0xff2a2418 : 0xff1f1b14;
            const auto edge = scene.aux || hover ? 0xfffbbf24 : 0xff6b552a;
            paint.card(box, fill, drop ? 0xff34d399 : edge, scene.aux || drop);
            caption(box, "Aux", scene.auxCount, scene.aux, 0xfffde68a, 0xffd6c28e);
            continue;
        }
        if (tile.target.kind != Kind::Add && tile.target.kind != Kind::Shelf)
            continue;
        const bool add = tile.target.kind == Kind::Add;
        const bool active = !add && scene.shelf;
        const bool hover = frame.hover == tile.target;
        const bool drop = add && hover && frame.drag.kind == Kind::Window;
        const auto ink = drop ? 0xff34d399 : active || hover ? 0xffc7d2fe : 0xffa4a4b0;
        paint.card(box, active ? 0xff282a40 : hover ? 0xff1e2030 : 0xff17171d,
                   drop ? 0xff34d399 : active || hover ? 0xff818cf8 : 0xff4a4a58, drop || active || hover);
        paint.text({box.x, box.y + 18, box.w, 36}, add ? "+" : "◧", ink, 26);
        paint.text({box.x + 4, box.y + 56, box.w - 8, 32}, add ? "New Space" : "Shelf", ink, 13);
    }
    if (source >= 0 && destination >= 0) {
        auto box = tiles[source].box;
        const auto limit = paint.event.monitor->m_size.x - box.w - 20;
        box.x = std::clamp(box.x + frame.pointer.x - frame.origin.x, 20.0, std::max(20.0, limit));
        box.y -= 4;
        drawSpace(source, box, destination, true);
    }
}

void drawWindows(const Painter& paint, const Frame& frame) {
    const auto& windows = frame.scene.windows;
    const auto tiles = frame.windowTiles();
    const auto size = paint.event.monitor->m_size;
    if (windows.empty())
        paint.text({0, gridTop, size.x, size.y - gridTop - 40}, "No windows in this space", 0xffa4a4b0, 17);
    PHLWINDOW dragged;
    CBox ghost;
    for (size_t i = 0; i < windows.size(); ++i) {
        const auto& tile = tiles[i];
        const auto& box = tile.box;
        const auto& window = windows[i];
        const bool hover = frame.drag.kind == Kind::Background && box.containsPoint(frame.pointer);
        const bool moving = frame.drag == tile.target;
        const bool pinned = static_cast<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED);
        paint.card(box, hover ? 0xff282832 : 0xff1f1f24, hover ? 0xff818cf8 : 0xff383842, hover);
        const double header = tile.preview.y - box.y;
        const double icon = std::min(18.0, header * 0.6);
        double x = box.x + 10;
        if (box.w > 100 && ShelfLabels::drawIcon(paint.event, window, paint.pixels({x, box.y + (header - icon) / 2, icon, icon})))
            x += icon + 7;
        const auto& control = tile.pin.empty() ? tile.close : tile.pin;
        const double end = hover && !control.empty() ? control.x - 6 : box.x + box.w - 10;
        auto title = window->metadata().title();
        if (title.empty())
            title = ShelfLabels::displayName(window);
        paint.text({x, box.y, end - x, header}, title, moving ? 0xff71717a : 0xfff4f4f5, 13, true, false);
        if (hover && !tile.close.empty())
            paint.closeButton(tile.close, frame.hover.kind == Kind::Close);
        if (hover && !tile.pin.empty()) {
            const bool hot = frame.hover.kind == Kind::Pin;
            paint.rect(tile.pin, pinned ? (hot ? 0xff4f46e5 : 0xff3730a3) : (hot ? 0xff585868 : 0xff3a3a44), 10);
            paint.text(tile.pin, pinned ? "◆" : "◇", 0xffffffff, 13);
        }
        if (!moving) {
            paint.preview(window, tile.preview);
            continue;
        }
        dragged = window;
        const auto extent = tile.preview.size() * 0.4;
        auto pos = frame.pointer - extent / 2;
        pos.x = std::clamp(pos.x, 0.0, size.x - extent.x);
        pos.y = std::clamp(pos.y, barTop + barHeight + 8, size.y - extent.y);
        ghost = CBox{pos, extent};
    }
    if (dragged) {
        paint.rect(ghost.copy().expand(2), 0xff818cf8, 3);
        paint.preview(dragged, ghost, 0.88F);
    }
}
}

void layout(Frame& frame, Vector2D size) {
    frame.tiles.reserve(frame.scene.spaces.size() + 3 + frame.scene.windows.size());
    layoutBar(frame, size.x);
    layoutWindows(frame, size);
}

void draw(const Event::SRenderStageEvent& event, const Frame& frame) {
    Painter paint{event, Shelf::renderPass(event), event.monitor->m_scale};
    paint.rect(CBox{{0, 0}, event.monitor->m_size}, 0xeb141418, 0, true);
    drawBar(paint, frame);
    if (event.monitor->m_size.y > gridTop)
        drawWindows(paint, frame);
}
}

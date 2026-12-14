#include "labels.hpp"
#include "shelf.hpp"

#include <hyprland/src/config/ConfigValue.hpp>
#include <hyprland/src/desktop/state/ViewState.hpp>
#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/event/EventBus.hpp>
#include <hyprland/src/managers/SessionLockManager.hpp>
#include <hyprland/src/managers/fullscreen/FullscreenController.hpp>
#include <hyprland/src/output/Monitor.hpp>
#include <hyprland/src/render/Context.hpp>
#include <hyprland/src/render/Renderer.hpp>
#include <hyprland/src/render/pass/RectPassElement.hpp>
#include <hyprland/src/render/pass/TexPassElement.hpp>
#include <hyprland/src/workspace/HLWorkspace.hpp>

#include <gio/gdesktopappinfo.h>
#include <gtk/gtk.h>
#include <lua.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <format>
#include <list>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {
struct DesktopEntry {
    std::string name;
    std::string icon;
};

struct Label {
    CBox box;
    int rows;
    std::vector<PHLWINDOWREF> members;

    bool operator==(const Label&) const = default;
};

std::unordered_map<std::string, std::vector<Label>> labels;
std::optional<std::pair<std::string, std::vector<Label>>> projection;
std::unordered_map<std::string, DesktopEntry> desktopIDs;
std::unordered_map<std::string, DesktopEntry> startupClasses;

class TextureCache {
  public:
    SP<Render::ITexture>* find(const std::string& key) {
        const auto match = index.find(key);
        if (match == index.end())
            return nullptr;
        order.splice(order.begin(), order, match->second);
        return &match->second->second;
    }

    SP<Render::ITexture>& insert(const std::string& key, SP<Render::ITexture> texture) {
        if (index.size() >= capacity) {
            index.erase(order.back().first);
            order.pop_back();
        }
        order.emplace_front(key, std::move(texture));
        index.emplace(key, order.begin());
        return order.front().second;
    }

    void clear() {
        index.clear();
        order.clear();
    }

  private:
    static constexpr size_t capacity = 256;
    std::list<std::pair<std::string, SP<Render::ITexture>>> order;
    std::unordered_map<std::string, decltype(order)::iterator> index;
};

TextureCache textTextures, iconTextures;
GtkIconTheme* iconTheme = nullptr;
bool desktopEntriesLoaded = false;

std::string folded(const std::string& input) {
    gchar* result = g_utf8_casefold(input.c_str(), -1);
    std::string value = result;
    g_free(result);
    return value;
}

std::string plainText(const std::string& input) {
    gchar* valid = g_utf8_make_valid(input.data(), input.size());
    std::string value = valid;
    g_free(valid);
    std::replace_if(value.begin(), value.end(), [](char c) { return c >= 0 && c < ' '; }, ' ');
    return value;
}

void loadDesktopEntries() {
    if (desktopEntriesLoaded)
        return;
    desktopEntriesLoaded = true;

    GList* apps = g_app_info_get_all();
    for (GList* item = apps; item; item = item->next) {
        auto* app = G_APP_INFO(item->data);
        if (!G_IS_DESKTOP_APP_INFO(app))
            continue;

        DesktopEntry entry;
        if (const auto* name = g_app_info_get_name(app))
            entry.name = name;
        if (auto* icon = g_app_info_get_icon(app)) {
            gchar* serialized = g_icon_to_string(icon);
            if (serialized)
                entry.icon = serialized;
            g_free(serialized);
        }
        if (const char* id = g_app_info_get_id(app)) {
            std::string_view desktopID = id;
            if (desktopID.ends_with(".desktop"))
                desktopID.remove_suffix(8);
            desktopIDs.try_emplace(folded(std::string{desktopID}), entry);
        }
        if (const auto* startupClass = g_desktop_app_info_get_startup_wm_class(G_DESKTOP_APP_INFO(app)); startupClass && *startupClass)
            startupClasses.try_emplace(folded(startupClass), entry);
    }
    g_list_free_full(apps, g_object_unref);
}

DesktopEntry application(const PHLWINDOW& window) {
    loadDesktopEntries();
    const auto& metadata = window->metadata();
    for (const auto* appID : {&metadata.appID(), &metadata.initialAppID()}) {
        auto id = folded(plainText(*appID));
        if (id.ends_with(".desktop"))
            id.resize(id.size() - 8);
        if (const auto match = desktopIDs.find(id); match != desktopIDs.end())
            return match->second;
        if (const auto match = startupClasses.find(id); match != startupClasses.end())
            return match->second;
    }
    return {plainText(metadata.appID().empty() ? metadata.initialAppID() : metadata.appID()), {}};
}

std::string settingsValue(const std::filesystem::path& path, const char* group, const char* key) {
    auto* settings = g_key_file_new();
    gchar* value = nullptr;
    if (g_key_file_load_from_file(settings, path.c_str(), G_KEY_FILE_NONE, nullptr))
        value = g_key_file_get_string(settings, group, key, nullptr);
    std::string result = value ? value : "";
    g_free(value);
    g_key_file_unref(settings);
    return result;
}

std::string configuredIconTheme() {
    const std::filesystem::path config = g_get_user_config_dir();
    if (const auto* desktop = g_getenv("XDG_CURRENT_DESKTOP"); desktop && std::string_view{desktop}.contains("KDE")) {
        if (auto kde = settingsValue(config / "kdeglobals", "Icons", "Theme"); !kde.empty())
            return kde;
    }
    for (const auto& base : {config, std::filesystem::path{"/etc"}}) {
        for (const auto* toolkit : {"gtk-3.0", "gtk-4.0"}) {
            if (auto gtk = settingsValue(base / toolkit / "settings.ini", "Settings", "gtk-icon-theme-name"); !gtk.empty())
                return gtk;
        }
    }

    auto* schemas = g_settings_schema_source_get_default();
    auto* schema = schemas ? g_settings_schema_source_lookup(schemas, "org.gnome.desktop.interface", TRUE) : nullptr;
    if (!schema)
        return "Adwaita";
    auto* settings = g_settings_new_full(schema, nullptr, nullptr);
    gchar* theme = g_settings_get_string(settings, "icon-theme");
    std::string result = theme && *theme ? theme : "Adwaita";
    g_free(theme);
    g_object_unref(settings);
    g_settings_schema_unref(schema);
    return result;
}

SP<Render::ITexture> iconTexture(const DesktopEntry& application, int size) {
    const auto key = std::format("{}:{}", size, application.icon);
    if (const auto cached = iconTextures.find(key))
        return *cached;

    if (!iconTheme) {
        iconTheme = gtk_icon_theme_new();
        const auto userIcons = std::filesystem::path{g_get_user_data_dir()} / "icons";
        gtk_icon_theme_prepend_search_path(iconTheme, userIcons.c_str());
        gtk_icon_theme_set_custom_theme(iconTheme, configuredIconTheme().c_str());
    }
    GtkIconInfo* info = nullptr;
    if (!application.icon.empty()) {
        if (auto* icon = g_icon_new_for_string(application.icon.c_str(), nullptr)) {
            info = gtk_icon_theme_lookup_by_gicon(iconTheme, icon, size, GTK_ICON_LOOKUP_FORCE_SIZE);
            g_object_unref(icon);
        }
    }
    if (!info)
        info = gtk_icon_theme_lookup_icon(iconTheme, "application-x-executable", size, GTK_ICON_LOOKUP_FORCE_SIZE);

    SP<Render::ITexture> texture;
    if (info) {
        if (auto* pixbuf = gtk_icon_info_load_icon(info, nullptr)) {
            auto* image = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, gdk_pixbuf_get_width(pixbuf), gdk_pixbuf_get_height(pixbuf));
            auto* context = cairo_create(image);
            gdk_cairo_set_source_pixbuf(context, pixbuf, 0, 0);
            cairo_paint(context);
            cairo_surface_flush(image);
            texture = g_pHyprRenderer->createTexture(image);
            cairo_destroy(context);
            cairo_surface_destroy(image);
            g_object_unref(pixbuf);
        }
        g_object_unref(info);
    }
    return iconTextures.insert(key, texture);
}

void drawTexture(const Event::SRenderStageEvent& event, const SP<Render::ITexture>& texture, const CBox& box, bool centered, float opacity = 1.0F) {
    if (!texture || !texture->ok())
        return;
    auto position = box.pos();
    if (centered)
        position.x += std::round((box.w - texture->m_size.x) / 2);
    position.y += std::round((box.h - texture->m_size.y) / 2);
    CTexPassElement::SRenderData data;
    data.tex = texture;
    data.box = CBox{position, texture->m_size};
    data.clipBox = box;
    data.a = opacity;
    Shelf::renderPass(event).add(makeUnique<CTexPassElement>(std::move(data)));
}

std::string fontFamily() {
    static const CConfigValue<Config::STRING> groupFont("group:groupbar:font_family");
    static const CConfigValue<Config::STRING> defaultFont("misc:font_family");
    if (groupFont.good() && !(*groupFont).empty() && *groupFont != "[[EMPTY]]")
        return *groupFont;
    return defaultFont.good() ? *defaultFont : "Sans";
}

constexpr std::array<uint32_t, 8> accents{0xff66bbaf, 0xffe3a378, 0xffa49ae3, 0xff86b3e2,
                                           0xffd88ba7, 0xffa4bf7c, 0xffd4bb73, 0xff87c2ce};


struct WindowAccent {
    PHLWINDOWREF window;
    size_t index;
};
std::unordered_map<uint64_t, WindowAccent> windowAccents;

size_t windowAccent(const PHLWINDOW& window) {
    const auto id = window->metadata().stableID();
    if (const auto it = windowAccents.find(id); it != windowAccents.end() && it->second.window == window)
        return it->second.index;
    std::array<size_t, accents.size()> usage{};
    std::erase_if(windowAccents, [&](const auto& entry) {
        const auto other = entry.second.window.lock();
        if (!other || !other->mapped())
            return true;
        if (other->m_workspace == window->m_workspace)
            ++usage[entry.second.index];
        return false;
    });
    const size_t index = std::ranges::min_element(usage) - usage.begin();
    windowAccents.insert_or_assign(id, WindowAccent{window, index});
    return index;
}

void damage(const std::vector<Label>& strips) {
    for (const auto& label : strips)
        g_pHyprRenderer->damageBox(label.box);
}

double numberField(lua_State* lua, const char* name) {
    lua_getfield(lua, -1, name);
    int numeric = 0;
    const double value = lua_tonumberx(lua, -1, &numeric);
    lua_pop(lua, 1);
    return numeric && std::isfinite(value) ? value : 0;
}

PHLWINDOW readWindow(lua_State* lua) {
    const char* value = lua_tostring(lua, -1);
    if (!value)
        return {};
    std::string_view address = value;
    if (address.starts_with("0x"))
        address.remove_prefix(2);
    uintptr_t pointer;
    const auto [end, error] = std::from_chars(address.data(), address.data() + address.size(), pointer, 16);
    if (error != std::errc{} || end != address.data() + address.size())
        return {};
    for (const auto& window : Desktop::viewState()->windows()) {
        if (reinterpret_cast<uintptr_t>(window.get()) == pointer)
            return window;
    }
    return {};
}

std::vector<Label> readLabels(lua_State* lua) {
    std::vector<Label> result;
    for (size_t i = 1; i <= lua_rawlen(lua, 2); ++i) {
        lua_rawgeti(lua, 2, i);
        if (lua_istable(lua, -1)) {
            const CBox box{numberField(lua, "x"), numberField(lua, "y"), numberField(lua, "w"), numberField(lua, "h")};
            const int rows = std::clamp(numberField(lua, "rows"), 0.0, 3.0);
            if (rows && !box.empty()) {
                Label label{box, rows, {}};
                if (lua_getfield(lua, -1, "members") == LUA_TTABLE) {
                    for (size_t member = 1; member <= lua_rawlen(lua, -1); ++member) {
                        lua_rawgeti(lua, -1, member);
                        if (const auto window = readWindow(lua))
                            label.members.push_back(window->m_self);
                        lua_pop(lua, 1);
                    }
                }
                lua_pop(lua, 1);
                if (!label.members.empty())
                    result.push_back(std::move(label));
            }
        }
        lua_pop(lua, 1);
    }
    return result;
}

std::vector<PHLWINDOW> visibleMembers(const Label& label, const PHLWORKSPACE& workspace) {
    std::vector<PHLWINDOW> result;
    for (const auto& member : label.members) {
        if (const auto window = member.lock(); window && window->mapped() && window->m_workspace == workspace)
            result.push_back(window);
    }
    return result;
}

void renderLabel(const Event::SRenderStageEvent& event, const Label& label, const std::vector<PHLWINDOW>& members) {
    const auto scale = event.monitor->m_scale;
    const auto pixels = [&](const CBox& rect) { return rect.copy().translate(-event.monitor->m_position).scale(scale).round(); };
    CRectPassElement::SRectData background;
    background.box = pixels(label.box);
    background.color = CHyprColor{0xff171c24};
    background.round = std::round(5 * scale);
    Shelf::renderPass(event).add(makeUnique<CRectPassElement>(background));

    const size_t marks = std::min<size_t>(3, members.size());
    const double inset = 9, side = 8, step = 3;
    const double markWidth = side + step * (marks - 1);
    const double gutter = label.box.w >= 60 ? markWidth + inset : 0;
    if (gutter) {
        const double x = label.box.x + label.box.w - gutter;
        const double y = label.box.y + (label.box.h - markWidth) / 2;
        for (size_t i = marks; i-- > 0;) {
            const CBox mark{x + step * i, y + step * (marks - 1 - i), side, side};
            CRectPassElement::SRectData outline;
            outline.box = pixels(mark.copy().expand(1));
            outline.color = background.color;
            outline.round = std::round(3 * scale);
            Shelf::renderPass(event).add(makeUnique<CRectPassElement>(outline));
            CRectPassElement::SRectData fill;
            fill.box = pixels(mark);
            fill.color = CHyprColor{accents[windowAccent(members[i])]};
            fill.round = std::round(2 * scale);
            Shelf::renderPass(event).add(makeUnique<CRectPassElement>(fill));
        }
    }

    const CHyprColor color{0xfff4f6fa}, muted{0xffced6df};
    const auto rowHeight = (label.box.h - 8) / label.rows;
    const auto row = [&](int index) { return CBox{label.box.x + 6, label.box.y + 4 + rowHeight * index, label.box.w - 12 - gutter, rowHeight}; };
    const auto drawApplication = [&](const CBox& bounds, const DesktopEntry& app, const std::string& name, const std::string& title = {}) {
        const auto iconSize = std::min(13.0, bounds.h);
        if (bounds.w <= iconSize + 4)
            return;
        const auto iconBounds = pixels({bounds.x, bounds.y, iconSize, bounds.h});
        const auto texture = iconTexture(app, std::max(1, static_cast<int>(std::round(iconSize * scale))));
        drawTexture(event, texture, iconBounds, true);
        const auto margin = texture ? iconSize + 4 : 0;
        const auto left = bounds.x + margin;
        const auto width = bounds.w - margin;
        const auto nameWidth = title.empty() ? width : width * 0.48;
        ShelfLabels::drawText(event, pixels({left, bounds.y, nameWidth, bounds.h}), name, color, 11, true);
        if (!title.empty())
            ShelfLabels::drawText(event, pixels({left + nameWidth + 4, bounds.y, width - nameWidth - 4, bounds.h}), title, muted, 10);
    };

    if (members.size() == 1) {
        const auto app = application(members.front());
        const auto title = plainText(members.front()->metadata().title());
        const auto name = app.name.empty() ? (title.empty() ? "Window" : title) : app.name;
        drawApplication(row(0), app, name);
        if (label.rows > 1 && !title.empty() && folded(title) != folded(name))
            ShelfLabels::drawText(event, pixels(row(1)), title, muted, 10);
        return;
    }

    std::vector<DesktopEntry> apps;
    for (const auto& member : members)
        apps.push_back(application(member));

    const bool overflow = members.size() > static_cast<size_t>(label.rows);
    const size_t shown = overflow && label.rows > 1 ? label.rows - 1 : std::min<size_t>(label.rows, members.size());
    for (size_t i = 0; i < shown; ++i) {
        const auto& app = apps[i];
        const auto title = plainText(members[i]->metadata().title());
        const auto name = app.name.empty() ? (title.empty() ? "Window" : title) : app.name;
        const bool repeated = !title.empty() && folded(title) != folded(name) &&
            std::ranges::count(apps, app.name, &DesktopEntry::name) > 1;
        auto bounds = row(i);
        if (overflow && label.rows == 1) {
            const auto count = std::format("+{}", members.size() - shown);
            const auto countWidth = std::min(bounds.w, 10.0 + count.size() * 7.0);
            ShelfLabels::drawText(event, pixels({bounds.x + bounds.w - countWidth, bounds.y, countWidth, bounds.h}), count, muted, 11, false, true);
            bounds.w -= countWidth;
        }
        drawApplication(bounds, app, name, repeated ? title : std::string{});
    }
    if (overflow && label.rows > 1)
        ShelfLabels::drawText(event, pixels(row(shown)), std::format("+{}", members.size() - shown), muted, 11);
}
}

namespace ShelfLabels {
int set(lua_State* lua) {
    const char* keyText = luaL_checkstring(lua, 1);
    if (!lua_isnoneornil(lua, 2))
        luaL_checktype(lua, 2, LUA_TTABLE);
    const std::string key = keyText;
    auto strips = readLabels(lua);
    if (lua_toboolean(lua, 3)) {
        if (projection && projection->first == key && projection->second == strips)
            return 0;
        clearProjection();
        if (const auto committed = labels.find(key); committed != labels.end())
            damage(committed->second);
        damage(strips);
        projection.emplace(key, std::move(strips));
        return 0;
    }
    if (projection && projection->first == key)
        clearProjection();
    if (const auto previous = labels.find(key); previous != labels.end()) {
        if (previous->second == strips)
            return 0;
        damage(previous->second);
        labels.erase(previous);
    }
    if (!strips.empty()) {
        loadDesktopEntries();
        damage(strips);
        labels.emplace(key, std::move(strips));
    }
    return 0;
}

void warm() {
    loadDesktopEntries();
}

void clearProjection() {
    if (!projection)
        return;
    damage(projection->second);
    if (const auto committed = labels.find(projection->first); committed != labels.end())
        damage(committed->second);
    projection.reset();
}

void clear() {
    clearProjection();
    for (const auto& [key, strips] : labels)
        damage(strips);
    labels.clear();
    windowAccents.clear();
    textTextures.clear();
    iconTextures.clear();
    desktopIDs.clear();
    startupClasses.clear();
    desktopEntriesLoaded = false;
    if (iconTheme)
        g_object_unref(std::exchange(iconTheme, nullptr));
}

void invalidate(const PHLWINDOW& window) {
    const auto damageWindowLabels = [&](const std::vector<Label>& strips) {
        for (const auto& strip : strips) {
            if (std::ranges::any_of(strip.members, [&](const auto& member) { return member == window; }))
                g_pHyprRenderer->damageBox(strip.box);
        }
    };
    for (const auto& [key, strips] : labels)
        damageWindowLabels(strips);
    if (projection)
        damageWindowLabels(projection->second);
}

std::string displayName(const PHLWINDOW& window) {
    if (!window)
        return "Window";
    auto app = application(window);
    if (!app.name.empty())
        return app.name;
    auto title = plainText(window->metadata().title());
    return title.empty() ? "Window" : title;
}

bool drawIcon(const Event::SRenderStageEvent& event, const PHLWINDOW& window, const CBox& pixelBox) {
    const auto texture = iconTexture(application(window), std::max(1, static_cast<int>(pixelBox.w)));
    if (!texture)
        return false;
    drawTexture(event, texture, pixelBox, true);
    return true;
}

void drawText(const Event::SRenderStageEvent& event, const CBox& pixelBox, const std::string& text,
              const CHyprColor& color, double logicalSize, bool bold, bool centered) {
    if (pixelBox.empty() || text.empty() || !event.context || !event.monitor)
        return;

    const auto family = fontFamily();
    const int size = std::max(1.0, std::round(logicalSize * event.monitor->m_scale));
    const auto width = std::max(1.0, std::floor(pixelBox.w));
    const int weight = bold ? 600 : 400;
    const auto value = plainText(text);
    const auto key = std::format("{}:{}:{}:{}:{}:{}:{}", size, width, color.getAsHex(), weight, centered, family, value);
    auto texture = textTextures.find(key);
    if (!texture) {
        Hyprgraphics::CTextResource::STextResourceData data;
        data.text = value;
        data.font = family;
        data.fontSize = size;
        data.color = color.asRGB();
        data.align = centered ? Hyprgraphics::CTextResource::TEXT_ALIGN_CENTER : Hyprgraphics::CTextResource::TEXT_ALIGN_LEFT;
        data.maxSize = Vector2D{width, 0.0};
        data.ellipsize = true;
        data.wrap = false;
        data.weight = weight;
        texture = &textTextures.insert(key, g_pHyprRenderer->renderText(std::move(data)));
    }
    drawTexture(event, *texture, pixelBox, centered, color.a);
}

void render(const Event::SRenderStageEvent& event) {
    if ((labels.empty() && !projection) || event.stage != RENDER_POST_WINDOWS || !event.context || !event.monitor ||
        event.monitor->m_activeSpecialWorkspace || g_pSessionLockManager->isSessionLocked())
        return;

    const auto workspace = event.monitor->m_activeWorkspace;
    if (!workspace || !workspace->isVisibleNotCovered() || Fullscreen::controller()->hasFullscreen(workspace))
        return;
    const auto numbered = workspace->numberedID();
    const auto key = numbered ? std::to_string(*numbered) : "name:" + workspace->addressableName();
    const auto committed = labels.find(key);
    const auto* strips = projection && projection->first == key ? &projection->second :
        (committed == labels.end() ? nullptr : &committed->second);
    if (!strips)
        return;
    const CBox bounds{event.monitor->m_position, event.monitor->m_size};
    for (const auto& strip : *strips) {
        if (!strip.box.overlaps(bounds))
            continue;
        const auto members = visibleMembers(strip, workspace);
        if (!members.empty())
            renderLabel(event, strip, members);
    }
}
}

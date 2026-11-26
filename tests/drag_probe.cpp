#include <hyprland/src/desktop/state/ViewState.hpp>
#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/event/EventBus.hpp>
#include <hyprland/src/plugins/PluginAPI.hpp>

#include <lua.hpp>
#include <array>
#include <chrono>
#include <fstream>

namespace {
using Desktop::View::IGeometric;

struct Sample {
    int64_t time;
    double x, y, width, height;
};

std::array<Sample, 1024> samples;
size_t count = 0;
PHLWINDOWREF observed;
CHyprSignalListener listener;

int begin(lua_State* lua) {
    const std::string_view title = luaL_checkstring(lua, 1);
    for (const auto& window : Desktop::viewState()->windows()) {
        if (window->metadata().initialTitle() == title) {
            observed = window;
            count = 0;
            return 0;
        }
    }
    return luaL_error(lua, "Window not found: %s", title.data());
}

int finish(lua_State* lua) {
    const auto path = luaL_checkstring(lua, 1);
    observed.reset();
    std::ofstream output(path);
    if (!output)
        return luaL_error(lua, "Cannot write render samples: %s", path);
    for (size_t index = 0; index < count; ++index) {
        const auto& sample = samples[index];
        output << sample.time << ',' << sample.x << ',' << sample.y << ','
               << sample.width << ',' << sample.height << '\n';
    }
    return 0;
}
}

APICALL EXPORT std::string PLUGIN_API_VERSION() {
    return HYPRLAND_API_VERSION;
}

APICALL EXPORT PLUGIN_DESCRIPTION_INFO PLUGIN_INIT(HANDLE handle) {
    if (std::string_view{__hyprland_api_get_hash()} != __hyprland_api_get_client_hash())
        throw std::runtime_error("Incompatible Hyprland API");
    listener = Event::bus()->m_events.render.stage.listen([](const Event::SRenderStageEvent& event) {
        if (event.stage != RENDER_POST || count == samples.size())
            return;
        if (const auto window = observed.lock()) {
            const auto now = std::chrono::steady_clock::now().time_since_epoch();
            const auto position = window->position(IGeometric::GEOMETRIC_CURRENT);
            const auto size = window->size(IGeometric::GEOMETRIC_CURRENT);
            samples[count++] = {std::chrono::duration_cast<std::chrono::nanoseconds>(now).count(),
                position.x, position.y, size.x, size.y};
        }
    });
    HyprlandAPI::addLuaFunction(handle, "dragprobe", "begin", begin);
    HyprlandAPI::addLuaFunction(handle, "dragprobe", "finish", finish);
    return {"dragprobe", "Nested drag render timing probe", "HyprShelf", "0.1"};
}

APICALL EXPORT void PLUGIN_EXIT() {
    listener.reset();
    observed.reset();
}

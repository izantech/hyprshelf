#pragma once

#include <lua.hpp>
#include <filesystem>
#include <unistd.h>

inline int saveStripEdge(lua_State* lua) {
    const std::string key = luaL_checkstring(lua, 1);
    const std::string edge = luaL_checkstring(lua, 2);
    if (edge != "left" && edge != "right" && edge != "top" && edge != "bottom")
        return luaL_error(lua, "invalid strip edge");

    const auto xdg = std::getenv("XDG_STATE_HOME");
    const auto home = std::getenv("HOME");
    std::filesystem::path dir;
    if (xdg && *xdg == '/')
        dir = xdg;
    else if (home && *home == '/')
        dir = std::filesystem::path(home) / ".local/state";
    else
        return luaL_error(lua, "unable to locate the state directory");

    dir /= "hyprshelf";
    std::string filename;
    for (unsigned char byte : key) {
        constexpr char hex[] = "0123456789abcdef";
        filename += hex[byte >> 4];
        filename += hex[byte & 15];
        if (filename.size() == 120) {
            dir /= filename;
            filename.clear();
        }
    }
    const auto destination = dir / (filename + ".edge");
    std::error_code error;
    std::filesystem::create_directories(dir, error);
    auto temporary = (dir / ".edge-XXXXXX").string();
    int fd = error ? -1 : mkstemp(temporary.data());
    if (fd < 0)
        return luaL_error(lua, "unable to create the strip preference");
    const auto written = write(fd, edge.data(), edge.size());
    if (close(fd) || written != static_cast<ssize_t>(edge.size()) || rename(temporary.c_str(), destination.c_str())) {
        unlink(temporary.c_str());
        return luaL_error(lua, "unable to save the strip preference");
    }
    return 0;
}

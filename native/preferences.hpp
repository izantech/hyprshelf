#pragma once

#include <lua.hpp>
#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>
#include <unistd.h>

inline std::filesystem::path stateDirectory() {
    const auto xdg = std::getenv("XDG_STATE_HOME");
    const auto home = std::getenv("HOME");
    std::filesystem::path dir;
    if (xdg && *xdg == '/')
        dir = xdg;
    else if (home && *home == '/')
        dir = std::filesystem::path(home) / ".local/state";
    else
        return {};

    return dir / "hyprshelf";
}

inline bool writeAll(int fd, std::string_view data) {
    while (!data.empty()) {
        const auto written = write(fd, data.data(), data.size());
        if (written < 0) {
            if (errno == EINTR)
                continue;
            return false;
        }
        data.remove_prefix(written);
    }
    return true;
}

inline bool savePreference(const std::filesystem::path& dir, const std::string& filename, std::string_view data) {
    const auto destination = dir / filename;
    std::error_code error;
    std::filesystem::create_directories(dir, error);
    if (error)
        return false;
    auto temporary = (dir / ".preference-XXXXXX").string();
    int fd = mkstemp(temporary.data());
    if (fd < 0)
        return false;
    const bool synced = writeAll(fd, data) && fsync(fd) == 0;
    if (close(fd) || !synced || rename(temporary.c_str(), destination.c_str())) {
        unlink(temporary.c_str());
        return false;
    }
    return true;
}

inline const char* writeStripPreference(std::string_view key, std::string_view suffix, std::string_view data) {
    auto dir = stateDirectory();
    if (dir.empty())
        return "unable to locate the state directory";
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
    return savePreference(dir, filename + "." + std::string{suffix}, data) ? nullptr : "unable to save the strip preference";
}

inline int saveStripEdge(lua_State* lua) {
    const char* key = luaL_checkstring(lua, 1);
    const std::string_view edge = luaL_checkstring(lua, 2);
    if (edge != "left" && edge != "right" && edge != "top" && edge != "bottom")
        return luaL_error(lua, "invalid strip edge");
    if (const char* failure = writeStripPreference(key, "edge", edge))
        return luaL_error(lua, "%s", failure);
    return 0;
}

inline int saveStripPreference(lua_State* lua) {
    const std::string_view key = luaL_checkstring(lua, 1);
    const std::string_view suffix = luaL_checkstring(lua, 2);
    const std::string_view data = luaL_checkstring(lua, 3);
    const bool valid = suffix == "size" || (suffix == "collapse" && (data == "0" || data == "1"));
    lua_pushboolean(lua, valid && !writeStripPreference(key, suffix, data));
    return 1;
}

inline int saveProfileState(lua_State* lua) {
    size_t filenameSize, dataSize;
    const char* filenameBytes = luaL_checklstring(lua, 1, &filenameSize);
    const char* data = luaL_checklstring(lua, 2, &dataSize);
    const std::string_view filename{filenameBytes, filenameSize};
    constexpr std::string_view prefix = "enabled-workspaces.";
    const auto name = filename.starts_with(prefix) ? filename.substr(prefix.size()) : std::string_view{};
    const bool valid = filename == "active-profile" || filename == "enabled-workspaces" ||
        (!name.empty() && name.size() <= 32 &&
         name.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-") == name.npos);
    const auto dir = stateDirectory();
    lua_pushboolean(lua, valid && !dir.empty() && savePreference(dir, std::string{filename}, {data, dataSize}));
    return 1;
}

#pragma once

#include <hyprland/src/desktop/DesktopTypes.hpp>
#include <hyprland/src/helpers/math/Math.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace ShelfMenu {
struct Member {
    std::string id;
    uintptr_t address;
    bool operator==(const Member&) const = default;
};

struct Card {
    CBox box;
    std::vector<Member> members;
    std::string focus;
};

struct Strip {
    std::string edge;
    CBox box;
    std::vector<Card> cards;
    bool collapse = false;
};

enum class Page { main, position, close };

struct Row {
    std::string label;
    const char* action = nullptr;
    std::optional<Page> submenu;
    const char* edge = nullptr;
    std::optional<std::string> member;
    bool destructive = false;
};

struct Panel {
    CBox box;
    double rowHeight = 34;
    std::vector<Row> rows;
    std::optional<size_t> selected;
    Page page = Page::main;
};

struct Hit {
    Page page;
    size_t index;
    bool operator==(const Hit&) const = default;
};

struct Menu {
    PHLMONITORREF monitor;
    std::string key;
    std::vector<Member> members;
    Vector2D anchor;
    Panel root;
    std::optional<Panel> child;
    std::optional<Hit> pressed;
};
}

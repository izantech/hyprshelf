CXX ?= g++
PKG_CONFIG ?= pkg-config
SOURCES := $(wildcard *.cpp)
HEADERS := $(wildcard *.hpp)
LUA_PC ?= lua5.5
PACKAGES ?= hyprland $(LUA_PC) libeis-1.0 gio-unix-2.0 gtk+-3.0

hyprshelf.so: $(SOURCES) $(HEADERS) ../shelf/model.lua ../shelf/profiles.lua ../hyprshelf.lua ../LICENSE ../THIRD_PARTY_NOTICES.md
	@printf 'const char probe[] = {\n#embed "/dev/null"\n};\n' | $(CXX) -std=c++23 -fsyntax-only -x c++ - >/dev/null 2>&1 \
		|| { echo "$(CXX) does not support #embed; GCC 15 or Clang 19 or newer is required (set CXX=...)" >&2; exit 1; }
	$(CXX) -std=c++23 -shared -fPIC -O2 $(CPPFLAGS) $(CXXFLAGS) \
		$$($(PKG_CONFIG) --cflags $(PACKAGES)) $(LDFLAGS) -o $@ $(SOURCES) \
		$$($(PKG_CONFIG) --libs gio-unix-2.0 gtk+-3.0)

.PHONY: clean
clean:
	rm -f hyprshelf.so

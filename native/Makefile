CXX ?= g++
PKG_CONFIG ?= pkg-config
SOURCES := $(wildcard *.cpp)
HEADERS := $(wildcard *.hpp)
PACKAGES := hyprland lua5.5 libeis-1.0 gio-unix-2.0 gtk+-3.0

hyprshelf.so: $(SOURCES) $(HEADERS) ../shelf/model.lua ../shelf/profiles.lua ../hyprshelf.lua ../LICENSE ../THIRD_PARTY_NOTICES.md
	$(CXX) -std=c++23 -shared -fPIC -O2 $(CPPFLAGS) $(CXXFLAGS) \
		$$($(PKG_CONFIG) --cflags $(PACKAGES)) $(LDFLAGS) -o $@ $(SOURCES) \
		$$($(PKG_CONFIG) --libs gio-unix-2.0 gtk+-3.0)

.PHONY: clean
clean:
	rm -f hyprshelf.so

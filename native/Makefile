CXX ?= g++
PKG_CONFIG ?= pkg-config

hyprshelf.so: main.cpp
	$(CXX) -std=c++23 -shared -fPIC -O2 $(CPPFLAGS) $(CXXFLAGS) \
		$$($(PKG_CONFIG) --cflags hyprland lua5.5 libeis-1.0) $(LDFLAGS) -o $@ $<

.PHONY: clean
clean:
	rm -f hyprshelf.so

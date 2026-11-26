#define _GNU_SOURCE
#include "viewporter.h"
#include "xdg-shell.h"
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>

static struct wl_display *display;
static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct wl_subcompositor *subcompositor;
static struct wp_viewporter *viewporter;
static struct wp_viewport *viewport;
static struct xdg_wm_base *wm;
static struct wl_surface *child;
static struct wl_subsurface *subsurface;
static bool phase;
static bool send_move;
static struct wl_seat *seat;
static struct wl_pointer *pointer;
static struct wl_surface *pointer_surface;

struct window {
    struct wl_surface *surface;
    struct xdg_surface *xdg;
    struct xdg_toplevel *toplevel;
    int width;
    int height;
    bool ready;
};
static struct window parent, dialog;

static void released(void *data, struct wl_buffer *buffer) { wl_buffer_destroy(buffer); }
static const struct wl_buffer_listener releases = {released};

static void paint(struct wl_surface *surface, int width, int height, uint32_t pixel) {
    const int margin_x = surface == child ? width / 2 : 0;
    const int margin_y = surface == child ? height / 2 : 0;
    const int buffer_width = width + 2 * margin_x;
    const int buffer_height = height + 2 * margin_y;
    int fd = memfd_create("hyprshelf-test", MFD_CLOEXEC);
    size_t bytes = (size_t)buffer_width * buffer_height * 4;
    if (fd < 0 || ftruncate(fd, bytes) < 0)
        abort();
    uint32_t *pixels = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (pixels == MAP_FAILED)
        abort();
    for (int y = 0; y < buffer_height; ++y) {
        for (int x = 0; x < buffer_width; ++x) {
            const bool inside = x >= margin_x && x < margin_x + width && y >= margin_y && y < margin_y + height;
            pixels[y * buffer_width + x] = inside ? pixel : 0xffffffff;
        }
    }
    munmap(pixels, bytes);
    struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, bytes);
    struct wl_buffer *buffer =
        wl_shm_pool_create_buffer(pool, 0, buffer_width, buffer_height, buffer_width * 4, WL_SHM_FORMAT_XRGB8888);
    wl_shm_pool_destroy(pool);
    close(fd);
    wl_buffer_add_listener(buffer, &releases, NULL);
    wl_surface_attach(surface, buffer, 0, 0);
    if (surface == child) {
        wp_viewport_set_source(viewport, wl_fixed_from_int(margin_x), wl_fixed_from_int(margin_y),
                               wl_fixed_from_int(width), wl_fixed_from_int(height));
        wp_viewport_set_destination(viewport, width, height);
    }
    wl_surface_damage_buffer(surface, 0, 0, buffer_width, buffer_height);
    wl_surface_commit(surface);
}

static void paint_child(void) {
    wl_subsurface_set_position(subsurface, parent.width / 2, parent.height / 4);
    paint(child, parent.width / 4, parent.height / 2, phase ? 0xff2040f0 : 0xffe02020);
    wl_surface_commit(parent.surface);
}

static void configure(void *data, struct xdg_surface *xdg, uint32_t serial) {
    struct window *window = data;
    xdg_surface_ack_configure(xdg, serial);
    paint(window->surface, window->width, window->height, window == &parent ? 0xff20e020 : 0xffd020e0);
    if (window == &parent) {
        paint_child();
        printf("%d %d\n", window->width, window->height);
        fflush(stdout);
    }
    window->ready = true;
}
static const struct xdg_surface_listener configures = {configure};

static void resize(void *data, struct xdg_toplevel *toplevel, int32_t width, int32_t height,
                   struct wl_array *states) {
    struct window *window = data;
    if (width > 0 && height > 0) {
        window->width = width;
        window->height = height;
    }
}
static void close_window(void *data, struct xdg_toplevel *toplevel) { exit(0); }
static const struct xdg_toplevel_listener top_events = {.configure = resize, .close = close_window};

static void ping(void *data, struct xdg_wm_base *base, uint32_t serial) { xdg_wm_base_pong(base, serial); }
static const struct xdg_wm_base_listener wm_events = {ping};


static void pointer_enter(void *data, struct wl_pointer *p, uint32_t serial,
                          struct wl_surface *surface, wl_fixed_t x, wl_fixed_t y) {
    pointer_surface = surface;
}

static void pointer_leave(void *data, struct wl_pointer *p, uint32_t serial, struct wl_surface *surface) {
    pointer_surface = NULL;
}

static void pointer_motion(void *data, struct wl_pointer *p, uint32_t time, wl_fixed_t x, wl_fixed_t y) {}
static void pointer_axis(void *data, struct wl_pointer *p, uint32_t time, uint32_t axis, wl_fixed_t value) {}

static void pointer_button(void *data, struct wl_pointer *p, uint32_t serial, uint32_t time,
                           uint32_t button, uint32_t state) {
    if (button != BTN_LEFT)
        return;
    if (state == WL_POINTER_BUTTON_STATE_RELEASED) {
        printf("release %u\n", serial);
        fflush(stdout);
    } else if (pointer_surface == parent.surface) {
        xdg_toplevel_move(parent.toplevel, seat, serial);
        wl_display_flush(display);
        printf("move %u\n", serial);
        fflush(stdout);
    }
}

static const struct wl_pointer_listener pointer_events = {
    .enter = pointer_enter, .leave = pointer_leave, .motion = pointer_motion,
    .button = pointer_button, .axis = pointer_axis,
};

static void seat_capabilities(void *data, struct wl_seat *seat, uint32_t capabilities) {
    if ((capabilities & WL_SEAT_CAPABILITY_POINTER) && !pointer) {
        pointer = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(pointer, &pointer_events, NULL);
    } else if (!(capabilities & WL_SEAT_CAPABILITY_POINTER) && pointer) {
        wl_pointer_destroy(pointer);
        pointer = NULL;
        pointer_surface = NULL;
    }
}

static const struct wl_seat_listener seat_events = {.capabilities = seat_capabilities};

static void global(void *data, struct wl_registry *registry, uint32_t name, const char *interface, uint32_t version) {
    if (!strcmp(interface, wl_compositor_interface.name))
        compositor = wl_registry_bind(registry, name, &wl_compositor_interface, 4);
    else if (!strcmp(interface, wl_shm_interface.name))
        shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
    else if (!strcmp(interface, wl_subcompositor_interface.name))
        subcompositor = wl_registry_bind(registry, name, &wl_subcompositor_interface, 1);
    else if (!strcmp(interface, wp_viewporter_interface.name))
        viewporter = wl_registry_bind(registry, name, &wp_viewporter_interface, 1);
    else if (!strcmp(interface, xdg_wm_base_interface.name))
        wm = wl_registry_bind(registry, name, &xdg_wm_base_interface, 1);
    else if (send_move && !strcmp(interface, wl_seat_interface.name)) {
        seat = wl_registry_bind(registry, name, &wl_seat_interface, 1);
        wl_seat_add_listener(seat, &seat_events, NULL);
    }
}
static void removed(void *data, struct wl_registry *registry, uint32_t name) {}
static const struct wl_registry_listener globals = {global, removed};

static void make_window(struct window *window, const char *title, int width, int height) {
    window->width = width;
    window->height = height;
    window->surface = wl_compositor_create_surface(compositor);
    window->xdg = xdg_wm_base_get_xdg_surface(wm, window->surface);
    xdg_surface_add_listener(window->xdg, &configures, window);
    window->toplevel = xdg_surface_get_toplevel(window->xdg);
    xdg_toplevel_add_listener(window->toplevel, &top_events, window);
    xdg_toplevel_set_title(window->toplevel, title);
    xdg_toplevel_set_app_id(window->toplevel, "hyprshelf-subsurface-test");
}

int main(int argc, char **argv) {
    send_move = argc > 2 && !strcmp(argv[1], "--move");
    display = wl_display_connect(NULL);
    if (!display)
        return 1;
    struct wl_registry *registry = wl_display_get_registry(display);
    wl_registry_add_listener(registry, &globals, NULL);
    if (wl_display_roundtrip(display) < 0 || !compositor || !shm || !subcompositor || !viewporter || !wm)
        return 2;
    xdg_wm_base_add_listener(wm, &wm_events, NULL);
    if (send_move && !seat)
        return 2;
    make_window(&parent, send_move ? argv[2] : "Subsurface test", 640, 480);
    child = wl_compositor_create_surface(compositor);
    viewport = wp_viewporter_get_viewport(viewporter, child);
    subsurface = wl_subcompositor_get_subsurface(subcompositor, child, parent.surface);
    wl_subsurface_set_desync(subsurface);
    wl_surface_commit(parent.surface);

    for (;;) {
        if (wl_display_roundtrip(display) < 0)
            return 3;
        if (parent.ready && !send_move && argc > 1 && !dialog.surface && access(argv[1], F_OK) == 0) {
            make_window(&dialog, "Transient test", 160, 120);
            xdg_toplevel_set_parent(dialog.toplevel, parent.toplevel);
            wl_surface_commit(dialog.surface);
        }
        if (parent.ready) {
            phase = !phase;
            paint_child();
        }
        usleep(230000);
    }
}

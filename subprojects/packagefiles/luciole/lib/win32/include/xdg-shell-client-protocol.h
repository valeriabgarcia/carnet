#pragma once

#include "wayland-client-protocol.h"

struct xdg_surface;
struct xdg_toplevel;
struct xdg_wm_base;

enum xdg_toplevel_state {
  XDG_TOPLEVEL_STATE_MAXIMIZED = 1,
  XDG_TOPLEVEL_STATE_FULLSCREEN = 2,
  XDG_TOPLEVEL_STATE_RESIZING = 3,
  XDG_TOPLEVEL_STATE_ACTIVATED = 4,
};

struct xdg_surface_listener {
  void (*configure)(void* data, xdg_surface* surface, std::uint32_t serial);
};

struct xdg_toplevel_listener {
  void (*configure)(void* data, xdg_toplevel* toplevel, std::int32_t width, std::int32_t height, wl_array* states);
  void (*close)(void* data, xdg_toplevel* toplevel);
  void (*configure_bounds)(void* data, xdg_toplevel* toplevel, std::int32_t width, std::int32_t height);
  void (*wm_capabilities)(void* data, xdg_toplevel* toplevel, wl_array* capabilities);
};

xdg_surface* xdg_wm_base_get_xdg_surface(xdg_wm_base* base, wl_surface* surface);
int xdg_surface_add_listener(xdg_surface* surface, const xdg_surface_listener* listener, void* data);
inline void xdg_surface_ack_configure(xdg_surface*, std::uint32_t) {}
void xdg_surface_destroy(xdg_surface* surface);
xdg_toplevel* xdg_surface_get_toplevel(xdg_surface* surface);

int xdg_toplevel_add_listener(xdg_toplevel* toplevel, const xdg_toplevel_listener* listener, void* data);
void xdg_toplevel_destroy(xdg_toplevel* toplevel);
void xdg_toplevel_set_title(xdg_toplevel* toplevel, const char* title);
inline void xdg_toplevel_set_app_id(xdg_toplevel*, const char*) {}
void xdg_toplevel_set_min_size(xdg_toplevel* toplevel, std::int32_t width, std::int32_t height);
void xdg_toplevel_move(xdg_toplevel* toplevel, wl_seat* seat, std::uint32_t serial);
void xdg_toplevel_resize(xdg_toplevel* toplevel, wl_seat* seat, std::uint32_t serial, std::uint32_t edges);
void xdg_toplevel_set_minimized(xdg_toplevel* toplevel);
void xdg_toplevel_set_maximized(xdg_toplevel* toplevel);
void xdg_toplevel_unset_maximized(xdg_toplevel* toplevel);
void xdg_toplevel_set_fullscreen(xdg_toplevel* toplevel, wl_output* output);
void xdg_toplevel_unset_fullscreen(xdg_toplevel* toplevel);
void xdg_toplevel_show_window_menu(
    xdg_toplevel* toplevel, wl_seat* seat, std::uint32_t serial, std::int32_t x, std::int32_t y
);

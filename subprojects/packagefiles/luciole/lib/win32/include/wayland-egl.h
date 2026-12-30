#pragma once

// ANGLE draws straight into the window and follows its size.

#include "wayland-client-protocol.h"

struct wl_egl_window;
wl_egl_window* wl_egl_window_create(wl_surface* surface, int width, int height);
void wl_egl_window_resize(wl_egl_window* window, int width, int height, int dx, int dy);
inline void wl_egl_window_destroy(wl_egl_window*) {}

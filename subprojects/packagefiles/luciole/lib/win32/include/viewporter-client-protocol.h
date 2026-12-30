#pragma once

#include "wayland-client-protocol.h"

struct wp_viewport;
struct wp_viewporter;

wp_viewport* wp_viewporter_get_viewport(wp_viewporter* viewporter, wl_surface* surface);
// Sizes a window that has not been shown yet; afterwards the user decides its size.
void wp_viewport_set_destination(wp_viewport* viewport, std::int32_t width, std::int32_t height);
inline void wp_viewport_set_source(wp_viewport*, wl_fixed_t, wl_fixed_t, wl_fixed_t, wl_fixed_t) {}
inline void wp_viewport_destroy(wp_viewport*) {}

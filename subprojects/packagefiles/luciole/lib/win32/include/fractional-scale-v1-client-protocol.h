#pragma once

#include "wayland-client-protocol.h"

struct wp_fractional_scale_manager_v1;
struct wp_fractional_scale_v1;

struct wp_fractional_scale_v1_listener {
  // scale is in 1/120ths: the DPI of the window's monitor.
  void (*preferred_scale)(void* data, wp_fractional_scale_v1* object, std::uint32_t scale);
};

wp_fractional_scale_v1*
wp_fractional_scale_manager_v1_get_fractional_scale(wp_fractional_scale_manager_v1* manager, wl_surface* surface);
int wp_fractional_scale_v1_add_listener(
    wp_fractional_scale_v1* object, const wp_fractional_scale_v1_listener* listener, void* data
);
void wp_fractional_scale_v1_destroy(wp_fractional_scale_v1* object);

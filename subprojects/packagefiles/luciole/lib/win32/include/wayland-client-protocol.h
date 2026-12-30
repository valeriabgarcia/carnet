#pragma once

// The part of the Wayland client API that the library's surface code calls, implemented on Win32 in
// win32/window.cpp. A wl_surface is a top-level window; objects without a Win32 counterpart do nothing.

#include <cstddef>
#include <cstdint>

struct wl_array {
  std::size_t size;
  std::size_t alloc;
  void* data;
};

struct wl_callback;
struct wl_compositor;
struct wl_display;
struct wl_output;
struct wl_region;
struct wl_seat;
struct wl_surface;

using wl_fixed_t = std::int32_t;
inline double wl_fixed_to_double(wl_fixed_t value) { return value / 256.0; }
inline wl_fixed_t wl_fixed_from_double(double value) { return static_cast<wl_fixed_t>(value * 256.0); }
inline wl_fixed_t wl_fixed_from_int(int value) { return value * 256; }

enum wl_pointer_axis { WL_POINTER_AXIS_VERTICAL_SCROLL = 0, WL_POINTER_AXIS_HORIZONTAL_SCROLL = 1 };
enum wl_pointer_axis_source {
  WL_POINTER_AXIS_SOURCE_WHEEL = 0,
  WL_POINTER_AXIS_SOURCE_FINGER = 1,
  WL_POINTER_AXIS_SOURCE_CONTINUOUS = 2,
  WL_POINTER_AXIS_SOURCE_WHEEL_TILT = 3,
};

struct wl_callback_listener {
  void (*done)(void* data, wl_callback* callback, std::uint32_t callbackData);
};

struct wl_surface_listener {
  void (*enter)(void* data, wl_surface* surface, wl_output* output);
  void (*leave)(void* data, wl_surface* surface, wl_output* output);
  void (*preferred_buffer_scale)(void* data, wl_surface* surface, std::int32_t factor);
  void (*preferred_buffer_transform)(void* data, wl_surface* surface, std::uint32_t transform);
};

wl_surface* wl_compositor_create_surface(wl_compositor* compositor);
void wl_surface_destroy(wl_surface* surface);
// Calls back once at the next display refresh.
wl_callback* wl_surface_frame(wl_surface* surface);
int wl_callback_add_listener(wl_callback* callback, const wl_callback_listener* listener, void* data);
void wl_callback_destroy(wl_callback* callback);
// Delivers the first configure of new windows.
int wl_display_roundtrip(wl_display* display);

inline int wl_surface_add_listener(wl_surface*, const wl_surface_listener*, void*) { return 0; }
inline void wl_surface_commit(wl_surface*) {}
inline void wl_surface_set_buffer_scale(wl_surface*, std::int32_t) {}
inline void wl_surface_set_input_region(wl_surface*, wl_region*) {}
inline void wl_surface_set_opaque_region(wl_surface*, wl_region*) {}
inline wl_region* wl_compositor_create_region(wl_compositor*) { return nullptr; }
inline void wl_region_add(wl_region*, std::int32_t, std::int32_t, std::int32_t, std::int32_t) {}
inline void wl_region_destroy(wl_region*) {}
inline int wl_display_flush(wl_display*) { return 0; }

#pragma once

// The keysym helpers of libxkbcommon, which has no Windows build; see win32/keysyms.cpp.

#include <cstddef>
#include <cstdint>
#include <xkbcommon/xkbcommon-keysyms.h>

using xkb_keysym_t = std::uint32_t;
enum xkb_keysym_flags { XKB_KEYSYM_NO_FLAGS = 0, XKB_KEYSYM_CASE_INSENSITIVE = 1 };

xkb_keysym_t xkb_keysym_from_name(const char* name, xkb_keysym_flags flags);
int xkb_keysym_get_name(xkb_keysym_t keysym, char* buffer, std::size_t size);
std::uint32_t xkb_keysym_to_utf32(xkb_keysym_t keysym);
int xkb_keysym_to_utf8(xkb_keysym_t keysym, char* buffer, std::size_t size);
xkb_keysym_t xkb_keysym_to_lower(xkb_keysym_t keysym);

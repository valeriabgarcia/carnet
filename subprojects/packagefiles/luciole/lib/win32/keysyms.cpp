#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <glib.h>
#include <string_view>
#include <utility>
#include <xkbcommon/xkbcommon.h>

namespace {
  constexpr std::pair<std::string_view, xkb_keysym_t> kNames[] = {
      {"space", XKB_KEY_space},
      {"exclam", XKB_KEY_exclam},
      {"quotedbl", XKB_KEY_quotedbl},
      {"numbersign", XKB_KEY_numbersign},
      {"dollar", XKB_KEY_dollar},
      {"percent", XKB_KEY_percent},
      {"ampersand", XKB_KEY_ampersand},
      {"apostrophe", XKB_KEY_apostrophe},
      {"parenleft", XKB_KEY_parenleft},
      {"parenright", XKB_KEY_parenright},
      {"asterisk", XKB_KEY_asterisk},
      {"plus", XKB_KEY_plus},
      {"comma", XKB_KEY_comma},
      {"minus", XKB_KEY_minus},
      {"period", XKB_KEY_period},
      {"slash", XKB_KEY_slash},
      {"colon", XKB_KEY_colon},
      {"semicolon", XKB_KEY_semicolon},
      {"less", XKB_KEY_less},
      {"equal", XKB_KEY_equal},
      {"greater", XKB_KEY_greater},
      {"question", XKB_KEY_question},
      {"at", XKB_KEY_at},
      {"bracketleft", XKB_KEY_bracketleft},
      {"backslash", XKB_KEY_backslash},
      {"bracketright", XKB_KEY_bracketright},
      {"asciicircum", XKB_KEY_asciicircum},
      {"underscore", XKB_KEY_underscore},
      {"grave", XKB_KEY_grave},
      {"braceleft", XKB_KEY_braceleft},
      {"bar", XKB_KEY_bar},
      {"braceright", XKB_KEY_braceright},
      {"asciitilde", XKB_KEY_asciitilde},
      {"0", XKB_KEY_0},
      {"1", XKB_KEY_1},
      {"2", XKB_KEY_2},
      {"3", XKB_KEY_3},
      {"4", XKB_KEY_4},
      {"5", XKB_KEY_5},
      {"6", XKB_KEY_6},
      {"7", XKB_KEY_7},
      {"8", XKB_KEY_8},
      {"9", XKB_KEY_9},
      {"a", XKB_KEY_a},
      {"b", XKB_KEY_b},
      {"c", XKB_KEY_c},
      {"d", XKB_KEY_d},
      {"e", XKB_KEY_e},
      {"f", XKB_KEY_f},
      {"g", XKB_KEY_g},
      {"h", XKB_KEY_h},
      {"i", XKB_KEY_i},
      {"j", XKB_KEY_j},
      {"k", XKB_KEY_k},
      {"l", XKB_KEY_l},
      {"m", XKB_KEY_m},
      {"n", XKB_KEY_n},
      {"o", XKB_KEY_o},
      {"p", XKB_KEY_p},
      {"q", XKB_KEY_q},
      {"r", XKB_KEY_r},
      {"s", XKB_KEY_s},
      {"t", XKB_KEY_t},
      {"u", XKB_KEY_u},
      {"v", XKB_KEY_v},
      {"w", XKB_KEY_w},
      {"x", XKB_KEY_x},
      {"y", XKB_KEY_y},
      {"z", XKB_KEY_z},
      {"A", XKB_KEY_A},
      {"B", XKB_KEY_B},
      {"C", XKB_KEY_C},
      {"D", XKB_KEY_D},
      {"E", XKB_KEY_E},
      {"F", XKB_KEY_F},
      {"G", XKB_KEY_G},
      {"H", XKB_KEY_H},
      {"I", XKB_KEY_I},
      {"J", XKB_KEY_J},
      {"K", XKB_KEY_K},
      {"L", XKB_KEY_L},
      {"M", XKB_KEY_M},
      {"N", XKB_KEY_N},
      {"O", XKB_KEY_O},
      {"P", XKB_KEY_P},
      {"Q", XKB_KEY_Q},
      {"R", XKB_KEY_R},
      {"S", XKB_KEY_S},
      {"T", XKB_KEY_T},
      {"U", XKB_KEY_U},
      {"V", XKB_KEY_V},
      {"W", XKB_KEY_W},
      {"X", XKB_KEY_X},
      {"Y", XKB_KEY_Y},
      {"Z", XKB_KEY_Z},
      {"ISO_Level3_Shift", XKB_KEY_ISO_Level3_Shift},
      {"ISO_Level5_Shift", XKB_KEY_ISO_Level5_Shift},
      {"ISO_Left_Tab", XKB_KEY_ISO_Left_Tab},
      {"BackSpace", XKB_KEY_BackSpace},
      {"Tab", XKB_KEY_Tab},
      {"Return", XKB_KEY_Return},
      {"Pause", XKB_KEY_Pause},
      {"Scroll_Lock", XKB_KEY_Scroll_Lock},
      {"Escape", XKB_KEY_Escape},
      {"Home", XKB_KEY_Home},
      {"Left", XKB_KEY_Left},
      {"Up", XKB_KEY_Up},
      {"Right", XKB_KEY_Right},
      {"Down", XKB_KEY_Down},
      {"Page_Up", XKB_KEY_Page_Up},
      {"Page_Down", XKB_KEY_Page_Down},
      {"End", XKB_KEY_End},
      {"Print", XKB_KEY_Print},
      {"Insert", XKB_KEY_Insert},
      {"Menu", XKB_KEY_Menu},
      {"Mode_switch", XKB_KEY_Mode_switch},
      {"Num_Lock", XKB_KEY_Num_Lock},
      {"KP_Enter", XKB_KEY_KP_Enter},
      {"KP_Page_Up", XKB_KEY_KP_Page_Up},
      {"KP_Page_Down", XKB_KEY_KP_Page_Down},
      {"KP_Multiply", XKB_KEY_KP_Multiply},
      {"KP_Add", XKB_KEY_KP_Add},
      {"KP_Separator", XKB_KEY_KP_Separator},
      {"KP_Subtract", XKB_KEY_KP_Subtract},
      {"KP_Decimal", XKB_KEY_KP_Decimal},
      {"KP_Divide", XKB_KEY_KP_Divide},
      {"KP_0", XKB_KEY_KP_0},
      {"KP_1", XKB_KEY_KP_1},
      {"KP_2", XKB_KEY_KP_2},
      {"KP_3", XKB_KEY_KP_3},
      {"KP_4", XKB_KEY_KP_4},
      {"KP_5", XKB_KEY_KP_5},
      {"KP_6", XKB_KEY_KP_6},
      {"KP_7", XKB_KEY_KP_7},
      {"KP_8", XKB_KEY_KP_8},
      {"KP_9", XKB_KEY_KP_9},
      {"F1", XKB_KEY_F1},
      {"F2", XKB_KEY_F2},
      {"F3", XKB_KEY_F3},
      {"F4", XKB_KEY_F4},
      {"F5", XKB_KEY_F5},
      {"F6", XKB_KEY_F6},
      {"F7", XKB_KEY_F7},
      {"F8", XKB_KEY_F8},
      {"F9", XKB_KEY_F9},
      {"F10", XKB_KEY_F10},
      {"F11", XKB_KEY_F11},
      {"F12", XKB_KEY_F12},
      {"F13", XKB_KEY_F13},
      {"F14", XKB_KEY_F14},
      {"F15", XKB_KEY_F15},
      {"F16", XKB_KEY_F16},
      {"F17", XKB_KEY_F17},
      {"F18", XKB_KEY_F18},
      {"F19", XKB_KEY_F19},
      {"F20", XKB_KEY_F20},
      {"F21", XKB_KEY_F21},
      {"F22", XKB_KEY_F22},
      {"F23", XKB_KEY_F23},
      {"F24", XKB_KEY_F24},
      {"Shift_L", XKB_KEY_Shift_L},
      {"Shift_R", XKB_KEY_Shift_R},
      {"Control_L", XKB_KEY_Control_L},
      {"Control_R", XKB_KEY_Control_R},
      {"Caps_Lock", XKB_KEY_Caps_Lock},
      {"Shift_Lock", XKB_KEY_Shift_Lock},
      {"Meta_L", XKB_KEY_Meta_L},
      {"Meta_R", XKB_KEY_Meta_R},
      {"Alt_L", XKB_KEY_Alt_L},
      {"Alt_R", XKB_KEY_Alt_R},
      {"Super_L", XKB_KEY_Super_L},
      {"Super_R", XKB_KEY_Super_R},
      {"Hyper_L", XKB_KEY_Hyper_L},
      {"Hyper_R", XKB_KEY_Hyper_R},
      {"Delete", XKB_KEY_Delete},
  };

  // Keysyms above this offset are Unicode code points.
  constexpr xkb_keysym_t kUnicodeOffset = 0x01000000;

  xkb_keysym_t fromUtf32(std::uint32_t codepoint) {
    return codepoint < 0x100 ? codepoint : kUnicodeOffset | codepoint;
  }
} // namespace

xkb_keysym_t xkb_keysym_from_name(const char* name, xkb_keysym_flags flags) {
  for (const auto& [known, sym] : kNames) {
    if (known == name) {
      return sym;
    }
  }
  if ((flags & XKB_KEYSYM_CASE_INSENSITIVE) != 0) {
    for (const auto& [known, sym] : kNames) {
      if (g_ascii_strcasecmp(known.data(), name) == 0) {
        return xkb_keysym_to_lower(sym);
      }
    }
  }
  if ((name[0] == 'U' || name[0] == 'u') && name[1] != '\0') {
    char* end = nullptr;
    const auto codepoint = g_ascii_strtoull(name + 1, &end, 16);
    if (*end == '\0' && codepoint >= 0x20 && codepoint <= 0x10FFFF) {
      return fromUtf32(static_cast<std::uint32_t>(codepoint));
    }
  }
  return XKB_KEY_NoSymbol;
}

int xkb_keysym_get_name(xkb_keysym_t keysym, char* buffer, std::size_t size) {
  for (const auto& [known, sym] : kNames) {
    if (sym == keysym) {
      return std::snprintf(buffer, size, "%s", known.data());
    }
  }
  const auto codepoint = xkb_keysym_to_utf32(keysym);
  return codepoint != 0 ? std::snprintf(buffer, size, "U%04X", codepoint) : -1;
}

std::uint32_t xkb_keysym_to_utf32(xkb_keysym_t keysym) {
  if ((keysym >= 0x20 && keysym <= 0x7E) || (keysym >= 0xA0 && keysym <= 0xFF)) {
    return keysym;
  }
  if (keysym >= kUnicodeOffset + 0x100 && keysym <= kUnicodeOffset + 0x10FFFF) {
    return keysym - kUnicodeOffset;
  }
  if (keysym >= XKB_KEY_KP_Multiply && keysym <= XKB_KEY_KP_9) {
    return keysym - 0xFF80;
  }
  switch (keysym) {
  case XKB_KEY_BackSpace:
  case XKB_KEY_Tab:
  case XKB_KEY_Return:
  case XKB_KEY_Escape:
    return keysym & 0x7F;
  case XKB_KEY_KP_Enter:
    return 0x0D;
  case XKB_KEY_Delete:
    return 0x7F;
  default:
    return 0;
  }
}

int xkb_keysym_to_utf8(xkb_keysym_t keysym, char* buffer, std::size_t size) {
  const auto codepoint = xkb_keysym_to_utf32(keysym);
  std::array<char, 6> text{};
  const int length = codepoint != 0 ? g_unichar_to_utf8(codepoint, text.data()) : 0;
  if (length == 0) {
    return 0;
  }
  if (static_cast<std::size_t>(length) >= size) {
    return -1;
  }
  std::memcpy(buffer, text.data(), static_cast<std::size_t>(length));
  buffer[length] = '\0';
  return length + 1;
}

xkb_keysym_t xkb_keysym_to_lower(xkb_keysym_t keysym) {
  if (keysym < 0x100 || keysym >= kUnicodeOffset) {
    if (const auto codepoint = xkb_keysym_to_utf32(keysym); codepoint != 0) {
      return fromUtf32(g_unichar_tolower(codepoint));
    }
  }
  return keysym;
}

// WaylandSeat on Win32: the window procedure reports pointer and focus events through the wl_pointer and wl_keyboard
// entry points; keys arrive as window messages.

#include "wayland/wayland_seat.h"

#include "cursor-shape-v1-client-protocol.h"
#include "wayland-client-protocol.h"
#include "win32/platform.h"
#include "win32/windows_headers.h"

#include <algorithm>
#include <optional>
#include <utility>
#include <xkbcommon/xkbcommon.h>

namespace {
  WaylandSeat* gSeat = nullptr;
  HCURSOR gCursor = nullptr;
  bool gCursorHidden = false;
  // The key event handleKeyboardKey() delivers; the wl_keyboard signature has no room for the decoded key.
  KeyboardEvent gKey;
  // A key whose auto-repeat the application stopped, until it is released.
  std::uint32_t gStoppedKey = 0;
  std::uint32_t gLastKey = 0;
  wchar_t gHighSurrogate = 0;

  bool held(int key) { return (GetKeyState(key) & 0x8000) != 0; }

  LPCWSTR cursorName(std::uint32_t shape) {
    switch (shape) {
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER:
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_GRAB:
      return IDC_HAND;
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_TEXT:
      return IDC_IBEAM;
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_WAIT:
      return IDC_WAIT;
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_CROSSHAIR:
      return IDC_CROSS;
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NOT_ALLOWED:
      return IDC_NO;
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_MOVE:
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_GRABBING:
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_ALL_SCROLL:
      return IDC_SIZEALL;
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_COL_RESIZE:
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_EW_RESIZE:
      return IDC_SIZEWE;
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_ROW_RESIZE:
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NS_RESIZE:
      return IDC_SIZENS;
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NWSE_RESIZE:
      return IDC_SIZENWSE;
    case WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NESW_RESIZE:
      return IDC_SIZENESW;
    default:
      return IDC_ARROW;
    }
  }

  std::uint32_t keysymForText(std::uint32_t codepoint) {
    return codepoint < 0x100 ? codepoint : 0x01000000U | codepoint;
  }

  // The keysym of a key that produced no text, or whose text a shortcut ignores.
  std::uint32_t keysymForKey(UINT key, bool extended, UINT scanCode) {
    if (key >= VK_F1 && key <= VK_F24) {
      return XKB_KEY_F1 + (key - VK_F1);
    }
    if (key >= VK_NUMPAD0 && key <= VK_NUMPAD9) {
      return XKB_KEY_KP_0 + (key - VK_NUMPAD0);
    }
    switch (key) {
    case VK_BACK: return XKB_KEY_BackSpace;
    case VK_TAB: return held(VK_SHIFT) ? XKB_KEY_ISO_Left_Tab : XKB_KEY_Tab;
    case VK_RETURN: return extended ? XKB_KEY_KP_Enter : XKB_KEY_Return;
    case VK_PAUSE: return XKB_KEY_Pause;
    case VK_SCROLL: return XKB_KEY_Scroll_Lock;
    case VK_CAPITAL: return XKB_KEY_Caps_Lock;
    case VK_NUMLOCK: return XKB_KEY_Num_Lock;
    case VK_ESCAPE: return XKB_KEY_Escape;
    case VK_SPACE: return XKB_KEY_space;
    case VK_PRIOR: return XKB_KEY_Page_Up;
    case VK_NEXT: return XKB_KEY_Page_Down;
    case VK_HOME: return XKB_KEY_Home;
    case VK_END: return XKB_KEY_End;
    case VK_LEFT: return XKB_KEY_Left;
    case VK_UP: return XKB_KEY_Up;
    case VK_RIGHT: return XKB_KEY_Right;
    case VK_DOWN: return XKB_KEY_Down;
    case VK_SNAPSHOT: return XKB_KEY_Print;
    case VK_INSERT: return XKB_KEY_Insert;
    case VK_DELETE: return XKB_KEY_Delete;
    case VK_APPS: return XKB_KEY_Menu;
    case VK_LWIN: return XKB_KEY_Super_L;
    case VK_RWIN: return XKB_KEY_Super_R;
    case VK_CONTROL: return extended ? XKB_KEY_Control_R : XKB_KEY_Control_L;
    case VK_MENU: return extended ? XKB_KEY_Alt_R : XKB_KEY_Alt_L;
    case VK_SHIFT:
      return MapVirtualKeyW(scanCode, MAPVK_VSC_TO_VK_EX) == VK_RSHIFT ? XKB_KEY_Shift_R : XKB_KEY_Shift_L;
    case VK_MULTIPLY: return XKB_KEY_KP_Multiply;
    case VK_ADD: return XKB_KEY_KP_Add;
    case VK_SEPARATOR: return XKB_KEY_KP_Separator;
    case VK_SUBTRACT: return XKB_KEY_KP_Subtract;
    case VK_DECIMAL: return XKB_KEY_KP_Decimal;
    case VK_DIVIDE: return XKB_KEY_KP_Divide;
    default: break;
    }
    // Letters keep their Latin key code in every layout, so shortcuts work in all of them.
    if (key >= 'A' && key <= 'Z') {
      return key - 'A' + XKB_KEY_a;
    }
    const UINT character = MapVirtualKeyW(key, MAPVK_VK_TO_CHAR) & 0xFFFF;
    return character >= 0x20 ? keysymForText(character) : XKB_KEY_NoSymbol;
  }

  void deliver(const KeyboardEvent& event) {
    gKey = event;
    WaylandSeat::handleKeyboardKey(
        gSeat, nullptr, win32::nextSerial(), static_cast<std::uint32_t>(GetMessageTime()), event.key,
        event.pressed ? 1U : 0U
    );
  }

  // Joins the halves of a character outside the basic plane; nothing until it is complete.
  std::optional<std::uint32_t> decode(wchar_t unit) {
    if (IS_HIGH_SURROGATE(unit)) {
      gHighSurrogate = unit;
      return std::nullopt;
    }
    const wchar_t high = std::exchange(gHighSurrogate, L'\0');
    if (IS_LOW_SURROGATE(unit)) {
      if (high == 0) {
        return std::nullopt;
      }
      return 0x10000U + ((static_cast<std::uint32_t>(high) - 0xD800U) << 10U) + (static_cast<std::uint32_t>(unit) - 0xDC00U);
    }
    return unit;
  }

  bool printable(std::uint32_t codepoint) { return codepoint >= 0x20 && codepoint != 0x7F; }

  void keyDown(HWND window, UINT key, LPARAM lParam, bool system) {
    const bool repeat = (lParam & (1 << 30)) != 0;
    const bool extended = (HIWORD(lParam) & KF_EXTENDED) != 0;
    const UINT scanCode = LOBYTE(HIWORD(lParam));

    // TranslateMessage() has already queued the text of this key, after any dead key.
    struct Character {
      std::uint32_t codepoint;
      bool dead;
    };
    std::vector<Character> text;
    MSG message{};
    while (PeekMessageW(
        &message, window, system ? WM_SYSCHAR : WM_CHAR, system ? WM_SYSDEADCHAR : WM_DEADCHAR, PM_REMOVE
    )) {
      if (const auto codepoint = decode(static_cast<wchar_t>(message.wParam))) {
        text.push_back({*codepoint, message.message == WM_DEADCHAR || message.message == WM_SYSDEADCHAR});
      }
    }
    if (repeat && gStoppedKey == key) {
      return;
    }
    gStoppedKey = 0;
    gLastKey = key;

    KeyboardEvent event{
        .sym = keysymForKey(key, extended, scanCode),
        .key = key,
        .modifiers = gSeat->keyboardModifiers(),
        .pressed = true,
        .repeat = repeat,
    };
    constexpr std::uint32_t kAltGr = KeyMod::Ctrl | KeyMod::Alt;
    if ((event.modifiers & kAltGr) == kAltGr
        && std::ranges::any_of(text, [](const auto& character) { return printable(character.codepoint); })) {
      event.modifiers &= ~kAltGr; // AltGr typed a character
    }
    const bool shortcut = (event.modifiers & (KeyMod::Ctrl | KeyMod::Alt | KeyMod::Super)) != 0;
    const bool keypad = event.sym >= XKB_KEY_KP_Multiply && event.sym <= XKB_KEY_KP_9;
    if (text.empty()) {
      event.utf32 = key == VK_PACKET ? 0 : shortcut || keypad ? xkb_keysym_to_utf32(event.sym) : 0;
      if (key == VK_BACK || key == VK_TAB || key == VK_RETURN || key == VK_ESCAPE || key == VK_DELETE) {
        event.utf32 = xkb_keysym_to_utf32(event.sym);
      }
      if (key != VK_PACKET) {
        deliver(event);
      }
      return;
    }
    // Usually one character; a dead key that does not combine gives its accent and then the letter.
    for (const auto& [codepoint, dead] : text) {
      event.utf32 = codepoint;
      event.preedit = dead;
      if (!shortcut && !keypad && printable(codepoint)) {
        event.sym = keysymForText(codepoint);
      }
      deliver(event);
      if (gSeat == nullptr) {
        return;
      }
    }
  }
} // namespace

WaylandSeat* win32::seat() { return gSeat; }

void win32::applyCursor() {
  SetCursor(gCursorHidden ? nullptr : gCursor != nullptr ? gCursor : LoadCursorW(nullptr, IDC_ARROW));
}

bool win32::keyMessage(HWND__* window, unsigned message, std::uintptr_t wParam, std::intptr_t lParam) {
  if (gSeat == nullptr) {
    return false;
  }
  if (message == WM_CHAR) {
    // Text without a key press, such as Alt with a keypad number.
    if (const auto codepoint = decode(static_cast<wchar_t>(wParam)); codepoint && printable(*codepoint)) {
      KeyboardEvent event{.sym = keysymForText(*codepoint), .utf32 = *codepoint, .pressed = true};
      deliver(event);
      event.pressed = false;
      if (gSeat != nullptr) {
        deliver(event);
      }
    }
    return true;
  }
  const auto key = static_cast<UINT>(LOWORD(wParam));
  if (key == VK_PROCESSKEY) {
    return false; // the input method took it
  }
  const bool system = message == WM_SYSKEYDOWN || message == WM_SYSKEYUP;
  if (system && (key == VK_F4 || key == VK_SPACE)) {
    return false; // Alt+F4 and Alt+Space belong to the window
  }
  if (message == WM_KEYDOWN || message == WM_SYSKEYDOWN) {
    keyDown(window, key, lParam, system);
    return true;
  }
  if (gStoppedKey == key) {
    gStoppedKey = 0;
  }
  deliver(
      {.sym = keysymForKey(key, (HIWORD(lParam) & KF_EXTENDED) != 0, LOBYTE(HIWORD(lParam))),
       .key = key,
       .modifiers = gSeat->keyboardModifiers()}
  );
  return true; // releasing Alt does not open the window menu
}

void WaylandSeat::bind(wl_seat* seat) {
  m_seat = seat;
  gSeat = this;
}

void WaylandSeat::cleanup() {
  if (gSeat == this) {
    gSeat = nullptr;
  }
  m_seat = nullptr;
}

void WaylandSeat::setPointerEventCallback(PointerEventCallback callback) {
  m_pointerEventCallback = std::move(callback);
}
void WaylandSeat::setKeyboardEventCallback(KeyboardEventCallback callback) {
  m_keyboardEventCallback = std::move(callback);
}
void WaylandSeat::setKeyboardFocusCallback(KeyboardFocusCallback callback) {
  m_keyboardFocusCallback = std::move(callback);
}
void WaylandSeat::setKeyboardModifiersCallback(KeyboardModifiersCallback callback) {
  m_keyboardModifiersCallback = std::move(callback);
}
void WaylandSeat::setLockKeysChangeCallback(LockKeysChangeCallback callback) {
  m_lockKeysChangeCallback = std::move(callback);
}
void WaylandSeat::setKeyboardLayoutChangeCallback(KeyboardLayoutChangeCallback callback) {
  m_keyboardLayoutChangeCallback = std::move(callback);
}

void WaylandSeat::setCursorShape(std::uint32_t /*serial*/, std::uint32_t shape) {
  gCursor = LoadCursorW(nullptr, cursorName(shape));
  gCursorHidden = false;
  if (m_lastPointerSurface != nullptr) {
    win32::applyCursor();
  }
}

void WaylandSeat::hideCursor(std::uint32_t /*serial*/) {
  gCursorHidden = true;
  if (m_lastPointerSurface != nullptr) {
    win32::applyCursor();
  }
}

void WaylandSeat::forgetSurface(wl_surface* surface) noexcept {
  if (m_lastPointerSurface == surface) {
    m_lastPointerSurface = nullptr;
    m_hasPointerPosition = false;
  }
  if (m_lastKeyboardSurface == surface) {
    m_lastKeyboardSurface = nullptr;
  }
}

// ── Pointer ───────────────────────────────────────────────────────────────────

void WaylandSeat::handlePointerEnter(
    void* data, wl_pointer* /*pointer*/, std::uint32_t serial, wl_surface* surface, std::int32_t sx, std::int32_t sy
) {
  auto* self = static_cast<WaylandSeat*>(data);
  self->m_lastSerial = serial;
  self->m_pointerEnterSerial = serial;
  self->m_lastPointerSurface = surface;
  self->m_lastPointerX = wl_fixed_to_double(sx);
  self->m_lastPointerY = wl_fixed_to_double(sy);
  self->m_hasPointerPosition = true;
  gCursorHidden = false;
  if (self->m_pointerEventCallback) {
    self->m_pointerEventCallback(
        {.type = PointerEvent::Type::Enter,
         .serial = serial,
         .surface = surface,
         .sx = self->m_lastPointerX,
         .sy = self->m_lastPointerY}
    );
  }
}

void WaylandSeat::handlePointerLeave(
    void* data, wl_pointer* /*pointer*/, std::uint32_t serial, wl_surface* surface
) {
  auto* self = static_cast<WaylandSeat*>(data);
  self->m_lastPointerSurface = nullptr;
  self->m_pointerEnterSerial = 0;
  self->m_hasPointerPosition = false;
  if (self->m_pointerEventCallback) {
    self->m_pointerEventCallback({.type = PointerEvent::Type::Leave, .serial = serial, .surface = surface});
  }
}

void WaylandSeat::handlePointerMotion(
    void* data, wl_pointer* /*pointer*/, std::uint32_t time, std::int32_t sx, std::int32_t sy
) {
  auto* self = static_cast<WaylandSeat*>(data);
  const double x = wl_fixed_to_double(sx);
  const double y = wl_fixed_to_double(sy);
  if (x == self->m_lastPointerX && y == self->m_lastPointerY) {
    return; // Windows also reports a still pointer
  }
  self->m_lastPointerX = x;
  self->m_lastPointerY = y;
  if (self->m_pointerEventCallback) {
    self->m_pointerEventCallback(
        {.type = PointerEvent::Type::Motion,
         .serial = self->m_pointerEnterSerial,
         .surface = self->m_lastPointerSurface,
         .sx = x,
         .sy = y,
         .time = time}
    );
  }
}

void WaylandSeat::handlePointerButton(
    void* data, wl_pointer* /*pointer*/, std::uint32_t serial, std::uint32_t time, std::uint32_t button,
    std::uint32_t state
) {
  auto* self = static_cast<WaylandSeat*>(data);
  self->m_lastSerial = serial;
  self->m_lastInputSource = InputSource::Pointer;
  if (self->m_pointerEventCallback) {
    self->m_pointerEventCallback(
        {.type = PointerEvent::Type::Button,
         .serial = serial,
         .surface = self->m_lastPointerSurface,
         .sx = self->m_lastPointerX,
         .sy = self->m_lastPointerY,
         .time = time,
         .button = button,
         .pressed = state != 0}
    );
  }
}

void WaylandSeat::handlePointerAxisValue120(
    void* data, wl_pointer* /*pointer*/, std::uint32_t axis, std::int32_t value120
) {
  auto* self = static_cast<WaylandSeat*>(data);
  self->m_pendingAxisDetents.at(axis) = {
      .valid = true,
      .discrete = value120 / WHEEL_DELTA,
      .value120 = value120,
      .lines = static_cast<float>(value120) / static_cast<float>(WHEEL_DELTA),
  };
}

void WaylandSeat::handlePointerAxis(
    void* data, wl_pointer* /*pointer*/, std::uint32_t time, std::uint32_t axis, std::int32_t value
) {
  auto* self = static_cast<WaylandSeat*>(data);
  const auto detent = std::exchange(self->m_pendingAxisDetents.at(axis), {});
  if (self->m_pointerEventCallback) {
    self->m_pointerEventCallback(
        {.type = PointerEvent::Type::Axis,
         .serial = self->m_pointerEnterSerial,
         .surface = self->m_lastPointerSurface,
         .sx = self->m_lastPointerX,
         .sy = self->m_lastPointerY,
         .time = time,
         .axis = axis,
         .axisSource = WL_POINTER_AXIS_SOURCE_WHEEL,
         .axisValue = wl_fixed_to_double(value),
         .axisDiscrete = detent.discrete,
         .axisValue120 = detent.value120,
         .axisLines = detent.lines}
    );
  }
}

// ── Keyboard ──────────────────────────────────────────────────────────────────

void WaylandSeat::handleKeyboardEnter(
    void* data, wl_keyboard* /*keyboard*/, std::uint32_t serial, wl_surface* surface, wl_array* /*keys*/
) {
  auto* self = static_cast<WaylandSeat*>(data);
  self->m_lastSerial = serial;
  self->m_lastKeyboardSurface = surface;
  if (const auto callback = self->m_keyboardFocusCallback) {
    callback(surface, true);
  }
}

void WaylandSeat::handleKeyboardLeave(
    void* data, wl_keyboard* /*keyboard*/, std::uint32_t /*serial*/, wl_surface* surface
) {
  auto* self = static_cast<WaylandSeat*>(data);
  if (self->m_lastKeyboardSurface == surface) {
    self->m_lastKeyboardSurface = nullptr;
  }
  if (const auto callback = self->m_keyboardFocusCallback) {
    callback(surface, false);
  }
}

void WaylandSeat::handleKeyboardKey(
    void* data, wl_keyboard* /*keyboard*/, std::uint32_t serial, std::uint32_t /*time*/, std::uint32_t /*key*/,
    std::uint32_t /*state*/
) {
  auto* self = static_cast<WaylandSeat*>(data);
  self->m_lastSerial = serial;
  self->m_lastInputSource = InputSource::Keyboard;
  if (self->m_keyboardEventCallback) {
    const KeyboardEvent event = gKey;
    self->m_keyboardEventCallback(event);
  }
}

// Windows repeats held keys itself.
int WaylandSeat::repeatPollTimeoutMs() const { return -1; }
void WaylandSeat::repeatTick() {}
void WaylandSeat::stopKeyRepeat() { gStoppedKey = gLastKey; }

std::uint32_t WaylandSeat::keyboardModifiers() const noexcept {
  return (held(VK_SHIFT) ? KeyMod::Shift : 0U) | (held(VK_CONTROL) ? KeyMod::Ctrl : 0U)
      | (held(VK_MENU) ? KeyMod::Alt : 0U) | (held(VK_LWIN) || held(VK_RWIN) ? KeyMod::Super : 0U);
}

std::string WaylandSeat::currentLayoutName() const { return {}; }
std::vector<std::string> WaylandSeat::layoutNames() const { return {}; }

WaylandSeat::LockKeysState WaylandSeat::lockKeysState() const {
  const auto on = [](int key) { return (GetKeyState(key) & 1) != 0; };
  return {.capsLock = on(VK_CAPITAL), .numLock = on(VK_NUMLOCK), .scrollLock = on(VK_SCROLL)};
}

double WaylandSeat::userIdleSeconds() const noexcept {
  LASTINPUTINFO info{sizeof(info), 0};
  return GetLastInputInfo(&info) != FALSE ? (GetTickCount() - info.dwTime) / 1000.0 : 0.0;
}

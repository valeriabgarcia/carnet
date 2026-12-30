#pragma once

// Internals shared by the Win32 implementation, and the few calls an application needs beyond the Wayland API.
// Free of <windows.h>, so any file can include it.

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

struct HWND__;
struct wl_surface;
class WaylandSeat;

namespace win32 {
  std::wstring wide(std::string_view text);
  std::string utf8(std::wstring_view text);

  // ── For applications ──
  HWND__* windowHandle(wl_surface* surface);
  // Files dropped on a window, with the drop's surface position. Without a callback drops are refused.
  void setFileDropCallback(std::function<void(std::vector<std::string> files, float x, float y)> callback);
  // Colors the title bar (0xRRGGBB); Windows 10 only takes its light or dark variant.
  void setCaptionColor(wl_surface* surface, std::uint32_t background, std::uint32_t text, bool dark);

  // ── For the main loop ──
  // Signaled when frame callbacks are due.
  std::int64_t frameEvent();
  void dispatchFrames();
  void dispatchMessages();
  // Runs one pass of the main loop while Windows runs its own, as it does when the user moves or sizes a window.
  void setModalPump(std::function<void()> pump);

  // ── Between the implementation files ──
  std::uint32_t nextSerial();
  WaylandSeat* seat();
  // Handles WM_[SYS]KEYDOWN/KEYUP/CHAR; false leaves the message to Windows.
  bool keyMessage(HWND__* window, unsigned message, std::uintptr_t wParam, std::intptr_t lParam);
  // Shows the cursor chosen for the window's content.
  void applyCursor();
  void textInputFocus(wl_surface* surface, bool entered);
  // Handles WM_IME_COMPOSITION and its neighbors; false leaves the message to Windows.
  bool imeMessage(wl_surface* surface, unsigned message, std::intptr_t lParam);
  // Buffer pixels per logical pixel.
  double scaleOf(wl_surface* surface);
} // namespace win32

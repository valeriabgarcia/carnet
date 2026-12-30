// Top-level windows behind the wl_surface, xdg_toplevel, viewport and fractional-scale calls of the surface code.

#include "core/log.h"
#include "fractional-scale-v1-client-protocol.h"
#include "linux/input-event-codes.h"
#include "viewporter-client-protocol.h"
#include "wayland-egl.h"
#include "wayland/wayland_seat.h"
#include "win32/platform.h"
#include "win32/windows_headers.h"
#include "xdg-shell-client-protocol.h"

#include <EGL/egl.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <condition_variable>
#include <exception>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

namespace {
  constexpr Logger kLog("win32");
  constexpr wchar_t kWindowClass[] = L"LucioleWindow";
  constexpr UINT_PTR kModalTimer = 1;
  constexpr UINT kConfigureMessage = WM_APP + 1;
} // namespace

struct wl_surface {
  HWND window = nullptr;
  std::uint32_t scale = 120; // 1/120ths
  int minWidth = 0;          // logical
  int minHeight = 0;
  bool configured = false; // got its first configure
  bool shown = false;
  bool sizingItself = false;
  bool modal = false; // the user is moving or sizing it
  bool fullscreen = false;
  bool pointerInside = false;
  unsigned buttons = 0; // held mouse buttons, by index in kButtons
  WINDOWPLACEMENT placement{};
  const xdg_surface_listener* surfaceListener = nullptr;
  void* surfaceData = nullptr;
  const xdg_toplevel_listener* toplevelListener = nullptr;
  void* toplevelData = nullptr;
  const wp_fractional_scale_v1_listener* scaleListener = nullptr;
  void* scaleData = nullptr;
};

struct wl_callback {
  wl_surface* surface = nullptr;
  const wl_callback_listener* listener = nullptr;
  void* data = nullptr;
};

namespace {
  std::vector<wl_surface*> gSurfaces;
  std::vector<wl_callback*> gFrames;
  std::function<void()> gModalPump;
  std::function<void(std::vector<std::string>, float, float)> gFileDrop;
  std::exception_ptr gException;

  // The role objects of a window are the window itself.
  template <typename T> wl_surface* self(T* object) { return reinterpret_cast<wl_surface*>(object); }
  template <typename T> T* role(wl_surface* surface) { return reinterpret_cast<T*>(surface); }

  // Signals an event at the next display refresh after a request. Waiting for the compositor blocks, so a thread does.
  class FrameClock {
  public:
    FrameClock() : m_event(CreateEventW(nullptr, TRUE, FALSE, nullptr)), m_thread([this] { run(); }) {}
    ~FrameClock() {
      {
        const std::scoped_lock lock(m_mutex);
        m_quit = true;
      }
      m_wake.notify_one();
      m_thread.join();
      CloseHandle(m_event);
    }
    FrameClock(const FrameClock&) = delete;
    FrameClock& operator=(const FrameClock&) = delete;

    HANDLE event() const { return m_event; }
    void request() {
      {
        const std::scoped_lock lock(m_mutex);
        m_requested = true;
      }
      m_wake.notify_one();
    }

  private:
    void run() {
      std::unique_lock lock(m_mutex);
      while (true) {
        m_wake.wait(lock, [this] { return m_requested || m_quit; });
        if (m_quit) {
          return;
        }
        m_requested = false;
        lock.unlock();
        if (FAILED(DwmFlush())) {
          Sleep(16);
        }
        SetEvent(m_event);
        lock.lock();
      }
    }

    HANDLE m_event;
    std::mutex m_mutex;
    std::condition_variable m_wake;
    bool m_requested = false;
    bool m_quit = false;
    std::thread m_thread;
  };

  FrameClock& frameClock() {
    static FrameClock clock;
    return clock;
  }

  int toPixels(int logical, std::uint32_t scale) {
    return static_cast<int>(std::lround(static_cast<double>(logical) * scale / 120.0));
  }

  // The logical size that covers the window; at fractional scales its last pixel may be cut.
  int toLogical(int pixels, std::uint32_t scale) {
    return std::max(1, static_cast<int>(std::ceil(pixels * 120.0 / scale)));
  }

  std::uint32_t scaleForDpi(UINT dpi) { return std::max(120U, dpi * 120U / USER_DEFAULT_SCREEN_DPI); }

  SIZE frameSize(HWND window, int clientWidth, int clientHeight) {
    RECT rect{0, 0, clientWidth, clientHeight};
    AdjustWindowRectExForDpi(
        &rect, static_cast<DWORD>(GetWindowLongPtrW(window, GWL_STYLE)), FALSE,
        static_cast<DWORD>(GetWindowLongPtrW(window, GWL_EXSTYLE)), GetDpiForWindow(window)
    );
    return {rect.right - rect.left, rect.bottom - rect.top};
  }

  // Tells the surface its size and state, as a compositor does.
  void configure(wl_surface& surface, bool chooseSize = false) {
    if (surface.toplevelListener == nullptr || surface.surfaceListener == nullptr || IsIconic(surface.window)) {
      return;
    }
    RECT client{};
    GetClientRect(surface.window, &client);
    std::array<std::uint32_t, 3> states{};
    std::size_t count = 0;
    if (IsZoomed(surface.window) && !surface.fullscreen) {
      states[count++] = XDG_TOPLEVEL_STATE_MAXIMIZED;
    }
    if (surface.fullscreen) {
      states[count++] = XDG_TOPLEVEL_STATE_FULLSCREEN;
    }
    if (GetForegroundWindow() == surface.window) {
      states[count++] = XDG_TOPLEVEL_STATE_ACTIVATED;
    }
    wl_array array{count * sizeof(std::uint32_t), sizeof(states), states.data()};
    surface.configured = true;
    surface.toplevelListener->configure(
        surface.toplevelData, role<xdg_toplevel>(&surface), chooseSize ? 0 : toLogical(client.right, surface.scale),
        chooseSize ? 0 : toLogical(client.bottom, surface.scale), &array
    );
    surface.surfaceListener->configure(surface.surfaceData, role<xdg_surface>(&surface), win32::nextSerial());
  }

  void runFrames(bool evenIfHidden) {
    const auto due = gFrames;
    for (auto* frame : due) {
      // An earlier callback may have destroyed this one. A minimized window gets no frames until it is restored.
      if (!std::ranges::contains(gFrames, frame) || (!evenIfHidden && IsIconic(frame->surface->window))) {
        continue;
      }
      std::erase(gFrames, frame);
      auto* surface = frame->surface;
      if (frame->listener != nullptr) {
        frame->listener->done(frame->data, frame, GetTickCount());
      }
      // The first frame is drawn, so the window appears with its content.
      if (std::ranges::contains(gSurfaces, surface) && !surface->shown) {
        surface->shown = true;
        ShowWindow(surface->window, SW_SHOWNORMAL);
        SetForegroundWindow(surface->window);
      }
    }
  }

  void pumpModal(wl_surface& surface) {
    if (surface.modal && gModalPump) {
      gModalPump();
    }
  }

  // ── Pointer ──

  constexpr std::array<std::uint32_t, 5> kButtons{BTN_LEFT, BTN_RIGHT, BTN_MIDDLE, BTN_SIDE, BTN_EXTRA};

  wl_fixed_t logicalPosition(int pixels, const wl_surface& surface) {
    return wl_fixed_from_double(pixels * 120.0 / surface.scale);
  }

  std::uint32_t messageTime() { return static_cast<std::uint32_t>(GetMessageTime()); }

  void pointerLeave(wl_surface& surface) {
    if (std::exchange(surface.pointerInside, false) && win32::seat() != nullptr) {
      WaylandSeat::handlePointerLeave(win32::seat(), nullptr, win32::nextSerial(), &surface);
    }
  }

  void pointerMotion(wl_surface& surface, int x, int y) {
    auto* seat = win32::seat();
    if (seat == nullptr) {
      return;
    }
    const auto sx = logicalPosition(x, surface);
    const auto sy = logicalPosition(y, surface);
    if (!surface.pointerInside) {
      surface.pointerInside = true;
      TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, surface.window, 0};
      TrackMouseEvent(&track);
      WaylandSeat::handlePointerEnter(seat, nullptr, win32::nextSerial(), &surface, sx, sy);
    } else {
      WaylandSeat::handlePointerMotion(seat, nullptr, messageTime(), sx, sy);
    }
  }

  void pointerButton(wl_surface& surface, std::size_t index, bool pressed) {
    const unsigned bit = 1U << index;
    if (((surface.buttons & bit) != 0) == pressed) {
      return;
    }
    surface.buttons ^= bit;
    // Drags continue outside the window until the last button is released.
    if (pressed) {
      SetCapture(surface.window);
    } else if (surface.buttons == 0 && GetCapture() == surface.window) {
      ReleaseCapture();
    }
    if (auto* seat = win32::seat()) {
      WaylandSeat::handlePointerButton(
          seat, nullptr, win32::nextSerial(), messageTime(), kButtons[index], pressed ? 1U : 0U
      );
    }
  }

  void releaseButtons(wl_surface& surface) {
    for (std::size_t i = 0; i < kButtons.size(); ++i) {
      pointerButton(surface, i, false);
    }
  }

  void wheel(wl_surface& surface, WPARAM wParam, LPARAM lParam, bool horizontal) {
    auto* seat = win32::seat();
    if (seat == nullptr) {
      return;
    }
    POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
    ScreenToClient(surface.window, &point);
    pointerMotion(surface, point.x, point.y);
    // Windows counts wheel turns away from the user as positive, Wayland towards the user.
    const int delta = GET_WHEEL_DELTA_WPARAM(wParam) * (horizontal ? 1 : -1);
    const std::uint32_t axis = horizontal ? WL_POINTER_AXIS_HORIZONTAL_SCROLL : WL_POINTER_AXIS_VERTICAL_SCROLL;
    WaylandSeat::handlePointerAxisValue120(seat, nullptr, axis, delta);
    // One detent is 15 units, as libinput reports it.
    WaylandSeat::handlePointerAxis(
        seat, nullptr, messageTime(), axis, wl_fixed_from_double(delta * 15.0 / WHEEL_DELTA)
    );
  }

  // ── Window state ──

  void setFullscreen(wl_surface& surface, bool fullscreen) {
    if (surface.fullscreen == fullscreen) {
      return;
    }
    surface.fullscreen = fullscreen;
    const auto style = GetWindowLongPtrW(surface.window, GWL_STYLE);
    if (fullscreen) {
      surface.placement.length = sizeof(surface.placement);
      GetWindowPlacement(surface.window, &surface.placement);
      MONITORINFO monitor{};
      monitor.cbSize = sizeof(monitor);
      GetMonitorInfoW(MonitorFromWindow(surface.window, MONITOR_DEFAULTTONEAREST), &monitor);
      const RECT& area = monitor.rcMonitor;
      SetWindowLongPtrW(surface.window, GWL_STYLE, style & ~static_cast<LONG_PTR>(WS_OVERLAPPEDWINDOW));
      SetWindowPos(
          surface.window, HWND_TOP, area.left, area.top, area.right - area.left, area.bottom - area.top,
          SWP_NOOWNERZORDER | SWP_FRAMECHANGED
      );
    } else {
      SetWindowLongPtrW(surface.window, GWL_STYLE, style | WS_OVERLAPPEDWINDOW);
      SetWindowPlacement(surface.window, &surface.placement);
      SetWindowPos(
          surface.window, nullptr, 0, 0, 0, 0,
          SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED
      );
    }
    configure(surface);
  }

  void filesDropped(wl_surface& surface, HDROP drop) {
    std::vector<std::string> files;
    const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
    for (UINT i = 0; i < count; ++i) {
      std::wstring path(DragQueryFileW(drop, i, nullptr, 0) + 1, L'\0');
      path.resize(DragQueryFileW(drop, i, path.data(), static_cast<UINT>(path.size())));
      files.push_back(win32::utf8(path));
    }
    POINT point{};
    DragQueryPoint(drop, &point);
    DragFinish(drop);
    if (gFileDrop && !files.empty()) {
      const double scale = surface.scale / 120.0;
      gFileDrop(std::move(files), static_cast<float>(point.x / scale), static_cast<float>(point.y / scale));
    }
  }

  void requestClose(wl_surface& surface) {
    if (surface.toplevelListener != nullptr) {
      surface.toplevelListener->close(surface.toplevelData, role<xdg_toplevel>(&surface));
    }
  }

  // The message's result, or nothing for Windows' default handling.
  std::optional<LRESULT> handle(wl_surface& surface, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_CLOSE:
      requestClose(surface);
      return 0;
    case WM_QUERYENDSESSION:
      // Close now, so the application saves and leaves by itself before Windows ends it.
      requestClose(surface);
      return TRUE;
    case WM_ERASEBKGND:
      return 1;
    case WM_PAINT:
      ValidateRect(surface.window, nullptr);
      return 0;
    case WM_SIZE:
      if (wParam == SIZE_MINIMIZED || !surface.configured || surface.sizingItself) {
        return 0;
      }
      configure(surface);
      if (surface.modal) {
        // Draw this size before Windows shows it.
        runFrames(true);
        pumpModal(surface);
      }
      frameClock().request();
      return 0;
    case kConfigureMessage:
      configure(surface);
      return 0;
    case WM_GETMINMAXINFO: {
      const SIZE least = frameSize(
          surface.window, toPixels(surface.minWidth, surface.scale), toPixels(surface.minHeight, surface.scale)
      );
      reinterpret_cast<MINMAXINFO*>(lParam)->ptMinTrackSize = {least.cx, least.cy};
      return 0;
    }
    case WM_DPICHANGED: {
      surface.scale = scaleForDpi(HIWORD(wParam));
      if (surface.scaleListener != nullptr) {
        surface.scaleListener->preferred_scale(
            surface.scaleData, role<wp_fractional_scale_v1>(&surface), surface.scale
        );
      }
      const RECT& rect = *reinterpret_cast<const RECT*>(lParam);
      SetWindowPos(
          surface.window, nullptr, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
          SWP_NOZORDER | SWP_NOACTIVATE
      );
      return 0;
    }
    case WM_ENTERSIZEMOVE:
      surface.modal = true;
      SetTimer(surface.window, kModalTimer, 10, nullptr);
      return 0;
    case WM_EXITSIZEMOVE:
      surface.modal = false;
      KillTimer(surface.window, kModalTimer);
      return 0;
    case WM_TIMER:
      if (wParam != kModalTimer) {
        return std::nullopt;
      }
      pumpModal(surface);
      return 0;
    case WM_ACTIVATE:
      if (surface.configured) {
        PostMessageW(surface.window, kConfigureMessage, 0, 0);
      }
      return std::nullopt; // sets the keyboard focus
    case WM_SETFOCUS:
      win32::textInputFocus(&surface, true);
      if (win32::seat() != nullptr) {
        WaylandSeat::handleKeyboardEnter(win32::seat(), nullptr, win32::nextSerial(), &surface, nullptr);
      }
      return 0;
    case WM_KILLFOCUS:
      win32::textInputFocus(&surface, false);
      if (win32::seat() != nullptr) {
        WaylandSeat::handleKeyboardLeave(win32::seat(), nullptr, win32::nextSerial(), &surface);
      }
      return 0;
    case WM_SETCURSOR:
      if (LOWORD(lParam) != HTCLIENT) {
        return std::nullopt;
      }
      win32::applyCursor();
      return TRUE;
    case WM_MOUSEMOVE:
      pointerMotion(surface, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
      return 0;
    case WM_MOUSELEAVE:
      pointerLeave(surface);
      return 0;
    case WM_CAPTURECHANGED:
      releaseButtons(surface);
      return 0;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP: {
      const bool pressed = message == WM_LBUTTONDOWN || message == WM_RBUTTONDOWN || message == WM_MBUTTONDOWN;
      const std::size_t index = message <= WM_LBUTTONUP ? 0 : message <= WM_RBUTTONUP ? 1 : 2;
      pointerMotion(surface, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
      pointerButton(surface, index, pressed);
      return 0;
    }
    case WM_XBUTTONDOWN:
    case WM_XBUTTONUP:
      pointerMotion(surface, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
      pointerButton(surface, GET_XBUTTON_WPARAM(wParam) == XBUTTON1 ? 3 : 4, message == WM_XBUTTONDOWN);
      return TRUE;
    case WM_MOUSEWHEEL:
      wheel(surface, wParam, lParam, false);
      return 0;
    case WM_MOUSEHWHEEL:
      wheel(surface, wParam, lParam, true);
      return 0;
    case WM_KEYDOWN:
    case WM_KEYUP:
    case WM_CHAR:
    case WM_SYSKEYDOWN:
    case WM_SYSKEYUP:
      return win32::keyMessage(surface.window, message, wParam, lParam) ? std::optional<LRESULT>(0) : std::nullopt;
    case WM_IME_STARTCOMPOSITION:
    case WM_IME_COMPOSITION:
    case WM_IME_ENDCOMPOSITION:
      return win32::imeMessage(&surface, message, lParam) ? std::optional<LRESULT>(0) : std::nullopt;
    case WM_IME_SETCONTEXT:
      // The text field shows the composition itself.
      return DefWindowProcW(
          surface.window, message, wParam, lParam & ~static_cast<LPARAM>(ISC_SHOWUICOMPOSITIONWINDOW)
      );
    case WM_DROPFILES:
      filesDropped(surface, reinterpret_cast<HDROP>(wParam));
      return 0;
    default:
      return std::nullopt;
    }
  }

  LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
      auto* created = static_cast<wl_surface*>(reinterpret_cast<const CREATESTRUCTW*>(lParam)->lpCreateParams);
      created->window = window;
      SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(created));
    }
    auto* surface = reinterpret_cast<wl_surface*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (surface != nullptr) {
      // Exceptions must not unwind through Windows; dispatchMessages() throws them on.
      try {
        if (const auto result = handle(*surface, message, wParam, lParam)) {
          return *result;
        }
      } catch (...) {
        if (!gException) {
          gException = std::current_exception();
        }
        return 0;
      }
    }
    return DefWindowProcW(window, message, wParam, lParam);
  }

  void registerWindowClass() {
    static const ATOM atom = [] {
      WNDCLASSEXW type{};
      type.cbSize = sizeof(type);
      type.lpfnWndProc = &windowProc;
      type.hInstance = GetModuleHandleW(nullptr);
      type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
      // Resource 1 is the application's icon, if it has one.
      type.hIcon = LoadIconW(type.hInstance, MAKEINTRESOURCEW(1));
      type.lpszClassName = kWindowClass;
      return RegisterClassExW(&type);
    }();
    if (atom == 0) {
      kLog.error("could not register the window class ({})", GetLastError());
    }
  }
} // namespace

// ── Surfaces and frames ───────────────────────────────────────────────────────

wl_surface* wl_compositor_create_surface(wl_compositor* /*compositor*/) {
  registerWindowClass();
  auto surface = std::make_unique<wl_surface>();
  if (CreateWindowExW(
          0, kWindowClass, L"", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
          nullptr, nullptr, GetModuleHandleW(nullptr), surface.get()
      ) == nullptr) {
    kLog.error("could not create a window ({})", GetLastError());
    return nullptr;
  }
  surface->scale = scaleForDpi(GetDpiForWindow(surface->window));
  DragAcceptFiles(surface->window, gFileDrop ? TRUE : FALSE);
  gSurfaces.push_back(surface.get());
  return surface.release();
}

void wl_surface_destroy(wl_surface* surface) {
  std::erase(gSurfaces, surface);
  SetWindowLongPtrW(surface->window, GWLP_USERDATA, 0);
  DestroyWindow(surface->window);
  delete surface;
}

wl_callback* wl_surface_frame(wl_surface* surface) {
  gFrames.push_back(new wl_callback{.surface = surface});
  frameClock().request();
  return gFrames.back();
}

int wl_callback_add_listener(wl_callback* callback, const wl_callback_listener* listener, void* data) {
  callback->listener = listener;
  callback->data = data;
  return 0;
}

void wl_callback_destroy(wl_callback* callback) {
  std::erase(gFrames, callback);
  delete callback;
}

int wl_display_roundtrip(wl_display* /*display*/) {
  const auto surfaces = gSurfaces;
  for (auto* surface : surfaces) {
    if (std::ranges::contains(gSurfaces, surface) && !surface->configured) {
      configure(*surface, true);
    }
  }
  return 0;
}

wl_egl_window* wl_egl_window_create(wl_surface* surface, int /*width*/, int /*height*/) {
  return reinterpret_cast<wl_egl_window*>(surface->window);
}

void wl_egl_window_resize(wl_egl_window* /*window*/, int /*width*/, int /*height*/, int /*dx*/, int /*dy*/) {
  // ANGLE reads the window's size itself, but only after presenting a frame, which it then loses. This has it do so for
  // the current surface now, before the frame is drawn.
  eglWaitNative(EGL_CORE_NATIVE_ENGINE);
}

wp_viewport* wp_viewporter_get_viewport(wp_viewporter* /*viewporter*/, wl_surface* surface) {
  return role<wp_viewport>(surface);
}

void wp_viewport_set_destination(wp_viewport* viewport, std::int32_t width, std::int32_t height) {
  auto& surface = *self(viewport);
  if (surface.shown || surface.sizingItself) {
    return;
  }
  MONITORINFO monitor{};
  monitor.cbSize = sizeof(monitor);
  GetMonitorInfoW(MonitorFromWindow(surface.window, MONITOR_DEFAULTTONEAREST), &monitor);
  const RECT& area = monitor.rcWork;
  const SIZE wanted = frameSize(surface.window, toPixels(width, surface.scale), toPixels(height, surface.scale));
  const int frameWidth = std::min<int>(wanted.cx, area.right - area.left);
  const int frameHeight = std::min<int>(wanted.cy, area.bottom - area.top);
  surface.sizingItself = true;
  SetWindowPos(
      surface.window, nullptr, area.left + (area.right - area.left - frameWidth) / 2,
      area.top + (area.bottom - area.top - frameHeight) / 2, frameWidth, frameHeight, SWP_NOZORDER | SWP_NOACTIVATE
  );
  surface.sizingItself = false;
  if (frameWidth < wanted.cx || frameHeight < wanted.cy) {
    PostMessageW(surface.window, kConfigureMessage, 0, 0); // a small screen: lay out for what fits
  }
}

wp_fractional_scale_v1*
wp_fractional_scale_manager_v1_get_fractional_scale(wp_fractional_scale_manager_v1* /*manager*/, wl_surface* surface) {
  return role<wp_fractional_scale_v1>(surface);
}

int wp_fractional_scale_v1_add_listener(
    wp_fractional_scale_v1* object, const wp_fractional_scale_v1_listener* listener, void* data
) {
  auto& surface = *self(object);
  surface.scaleListener = listener;
  surface.scaleData = data;
  // Known at once, unlike on Wayland, so the first frame is sharp.
  listener->preferred_scale(data, object, surface.scale);
  return 0;
}

void wp_fractional_scale_v1_destroy(wp_fractional_scale_v1* object) { self(object)->scaleListener = nullptr; }

// ── Top-level role ────────────────────────────────────────────────────────────

xdg_surface* xdg_wm_base_get_xdg_surface(xdg_wm_base* /*base*/, wl_surface* surface) {
  return role<xdg_surface>(surface);
}

int xdg_surface_add_listener(xdg_surface* object, const xdg_surface_listener* listener, void* data) {
  self(object)->surfaceListener = listener;
  self(object)->surfaceData = data;
  return 0;
}

void xdg_surface_destroy(xdg_surface* object) { self(object)->surfaceListener = nullptr; }

xdg_toplevel* xdg_surface_get_toplevel(xdg_surface* object) { return role<xdg_toplevel>(self(object)); }

int xdg_toplevel_add_listener(xdg_toplevel* object, const xdg_toplevel_listener* listener, void* data) {
  self(object)->toplevelListener = listener;
  self(object)->toplevelData = data;
  return 0;
}

void xdg_toplevel_destroy(xdg_toplevel* object) { self(object)->toplevelListener = nullptr; }

void xdg_toplevel_set_title(xdg_toplevel* object, const char* title) {
  SetWindowTextW(self(object)->window, win32::wide(title).c_str());
}

void xdg_toplevel_set_min_size(xdg_toplevel* object, std::int32_t width, std::int32_t height) {
  self(object)->minWidth = width;
  self(object)->minHeight = height;
}

void xdg_toplevel_move(xdg_toplevel* object, wl_seat* /*seat*/, std::uint32_t /*serial*/) {
  auto& surface = *self(object);
  releaseButtons(surface);
  pointerLeave(surface);
  // Posted: Windows moves the window in a loop of its own, which must not start inside an input callback.
  PostMessageW(surface.window, WM_SYSCOMMAND, SC_MOVE | HTCAPTION, 0);
}

void xdg_toplevel_resize(xdg_toplevel* object, wl_seat* /*seat*/, std::uint32_t /*serial*/, std::uint32_t edges) {
  // Wayland edges: top 1, bottom 2, left 4, right 8. SC_SIZE counts left 1, right 2, top 3, bottom 6 and adds them up.
  const WPARAM direction = ((edges & 1U) != 0 ? 3U : 0U) + ((edges & 2U) != 0 ? 6U : 0U)
      + ((edges & 4U) != 0 ? 1U : 0U) + ((edges & 8U) != 0 ? 2U : 0U);
  auto& surface = *self(object);
  releaseButtons(surface);
  pointerLeave(surface);
  PostMessageW(surface.window, WM_SYSCOMMAND, SC_SIZE | direction, 0);
}

void xdg_toplevel_set_minimized(xdg_toplevel* object) { ShowWindow(self(object)->window, SW_MINIMIZE); }
void xdg_toplevel_set_maximized(xdg_toplevel* object) { ShowWindow(self(object)->window, SW_MAXIMIZE); }
void xdg_toplevel_unset_maximized(xdg_toplevel* object) { ShowWindow(self(object)->window, SW_RESTORE); }
void xdg_toplevel_set_fullscreen(xdg_toplevel* object, wl_output* /*output*/) { setFullscreen(*self(object), true); }
void xdg_toplevel_unset_fullscreen(xdg_toplevel* object) { setFullscreen(*self(object), false); }

void xdg_toplevel_show_window_menu(
    xdg_toplevel* object, wl_seat* /*seat*/, std::uint32_t /*serial*/, std::int32_t x, std::int32_t y
) {
  auto& surface = *self(object);
  POINT point{toPixels(x, surface.scale), toPixels(y, surface.scale)};
  ClientToScreen(surface.window, &point);
  const int command = TrackPopupMenu(
      GetSystemMenu(surface.window, FALSE), TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, 0, surface.window,
      nullptr
  );
  if (command != 0) {
    PostMessageW(surface.window, WM_SYSCOMMAND, static_cast<WPARAM>(command), 0);
  }
}

// ── win32:: ───────────────────────────────────────────────────────────────────

std::wstring win32::wide(std::string_view text) {
  std::wstring out(text.size(), L'\0');
  out.resize(static_cast<std::size_t>(MultiByteToWideChar(
      CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), static_cast<int>(out.size())
  )));
  return out;
}

std::string win32::utf8(std::wstring_view text) {
  std::string out(text.size() * 3, '\0');
  out.resize(static_cast<std::size_t>(WideCharToMultiByte(
      CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), static_cast<int>(out.size()), nullptr,
      nullptr
  )));
  return out;
}

HWND__* win32::windowHandle(wl_surface* surface) { return surface != nullptr ? surface->window : nullptr; }

double win32::scaleOf(wl_surface* surface) { return surface->scale / 120.0; }

void win32::setFileDropCallback(std::function<void(std::vector<std::string>, float, float)> callback) {
  gFileDrop = std::move(callback);
  for (auto* surface : gSurfaces) {
    DragAcceptFiles(surface->window, gFileDrop ? TRUE : FALSE);
  }
}

void win32::setCaptionColor(wl_surface* surface, std::uint32_t background, std::uint32_t text, bool dark) {
  const auto colorref = [](std::uint32_t rgb) -> COLORREF {
    return RGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
  };
  const auto set = [&](DWORD attribute, const auto& value) {
    DwmSetWindowAttribute(surface->window, attribute, &value, sizeof(value));
  };
  // By number: older SDK headers lack the names, and older Windows versions refuse them harmlessly.
  set(20, static_cast<BOOL>(dark)); // DWMWA_USE_IMMERSIVE_DARK_MODE
  set(35, colorref(background));    // DWMWA_CAPTION_COLOR
  set(36, colorref(text));          // DWMWA_TEXT_COLOR
}

std::int64_t win32::frameEvent() { return reinterpret_cast<std::int64_t>(frameClock().event()); }

void win32::dispatchFrames() {
  if (WaitForSingleObject(frameClock().event(), 0) == WAIT_OBJECT_0) {
    ResetEvent(frameClock().event());
    runFrames(false);
  }
}

void win32::dispatchMessages() {
  MSG message{};
  // Bounded, so a flood of input cannot keep frames from being drawn.
  for (int i = 0; i < 64 && PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE); ++i) {
    TranslateMessage(&message);
    DispatchMessageW(&message);
    if (gException) {
      std::rethrow_exception(std::exchange(gException, nullptr));
    }
  }
}

void win32::setModalPump(std::function<void()> pump) { gModalPump = std::move(pump); }

std::uint32_t win32::nextSerial() {
  static std::uint32_t serial = 0;
  return ++serial == 0 ? ++serial : serial;
}

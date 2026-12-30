// WaylandConnection on Win32. There is no display server to connect to: its "globals" are always present, and the
// surface code reaches Win32 through the functions in win32/include.

#include "wayland/wayland_connection.h"

#include "wayland/text_input_service.h"
#include "win32/platform.h"
#include "win32/windows_headers.h"

#include <utility>

WaylandConnection::WaylandConnection(Purpose purpose) : m_purpose(purpose) {
  m_seatHandler.setKeyboardFocusCallback([this](wl_surface* surface, bool entered) {
    const std::weak_ptr<int> alive = m_aliveToken;
    if (m_textInputService != nullptr) {
      m_textInputService->onKeyboardFocusSurface(surface, entered);
    }
    if (alive.expired()) {
      return;
    }
    if (const auto callback = m_keyboardFocusCallback) {
      callback(surface, entered);
    }
  });
}

WaylandConnection::~WaylandConnection() {
  m_aliveToken.reset();
  cleanup();
}

bool WaylandConnection::connect() {
  if (m_display != nullptr) {
    return true;
  }
  // Harmless when the application's manifest already says so.
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  // EGL's native display is a device context.
  m_display = reinterpret_cast<wl_display*>(GetDC(nullptr));
  // Never dereferenced: they only say that the interface is there.
  m_compositor = reinterpret_cast<wl_compositor*>(this);
  m_seat = reinterpret_cast<wl_seat*>(this);
  m_xdgWmBase = reinterpret_cast<xdg_wm_base*>(this);
  m_fractionalScaleManager = reinterpret_cast<wp_fractional_scale_manager_v1*>(this);
  m_viewporter = reinterpret_cast<wp_viewporter*>(this);
  m_textInputManager = reinterpret_cast<zwp_text_input_manager_v3*>(this);
  m_seatHandler.bind(m_seat);
  bindTextInputService();
  return m_display != nullptr;
}

void WaylandConnection::cleanup() {
  for (auto it = m_extensions.rbegin(); it != m_extensions.rend(); ++it) {
    it->second->releaseGlobals();
  }
  if (m_textInputService != nullptr) {
    m_textInputService->cleanup();
  }
  m_seatHandler.cleanup();
  if (m_display != nullptr) {
    ReleaseDC(nullptr, reinterpret_cast<HDC>(m_display));
    m_display = nullptr;
  }
}

void WaylandConnection::replayGlobals(WaylandExtension& /*extension*/) {}

void WaylandConnection::bindTextInputService() {
  if (m_textInputService != nullptr && m_textInputManager != nullptr) {
    m_textInputService->bind(m_textInputManager, m_seat);
  }
}

void WaylandConnection::setTextInputService(TextInputService* textInputService) {
  m_textInputService = textInputService;
  bindTextInputService();
}

void WaylandConnection::setPointerEventCallback(WaylandSeat::PointerEventCallback callback) {
  m_seatHandler.setPointerEventCallback(std::move(callback));
}
void WaylandConnection::setKeyboardEventCallback(WaylandSeat::KeyboardEventCallback callback) {
  m_seatHandler.setKeyboardEventCallback(std::move(callback));
}
void WaylandConnection::setKeyboardFocusCallback(WaylandSeat::KeyboardFocusCallback callback) {
  m_keyboardFocusCallback = std::move(callback);
}
void WaylandConnection::setCursorShape(std::uint32_t serial, std::uint32_t shape) {
  m_seatHandler.setCursorShape(serial, shape);
}
void WaylandConnection::hideCursor(std::uint32_t serial) { m_seatHandler.hideCursor(serial); }

int WaylandConnection::repeatPollTimeoutMs() const { return m_seatHandler.repeatPollTimeoutMs(); }
void WaylandConnection::repeatTick() { m_seatHandler.repeatTick(); }
void WaylandConnection::stopKeyRepeat() { m_seatHandler.stopKeyRepeat(); }

bool WaylandConnection::isConnected() const noexcept { return m_display != nullptr; }
bool WaylandConnection::hasXdgShell() const noexcept { return m_xdgWmBase != nullptr; }
bool WaylandConnection::hasFractionalScale() const noexcept { return m_fractionalScaleManager != nullptr; }
wp_fractional_scale_manager_v1* WaylandConnection::fractionalScaleManager() const noexcept {
  return m_fractionalScaleManager;
}
wp_viewporter* WaylandConnection::viewporter() const noexcept { return m_viewporter; }
wl_display* WaylandConnection::display() const noexcept { return m_display; }
wl_compositor* WaylandConnection::compositor() const noexcept { return m_compositor; }
wl_seat* WaylandConnection::seat() const noexcept { return m_seatHandler.seat(); }
xdg_wm_base* WaylandConnection::xdgWmBase() const noexcept { return m_xdgWmBase; }
std::string WaylandConnection::describeDisplayError(int /*operationErrno*/) const { return "no window station"; }

// Outputs are not modeled: each window follows the DPI of the monitor it is on.
const std::vector<WaylandOutput>& WaylandConnection::outputs() const noexcept { return m_outputs; }
WaylandOutput* WaylandConnection::findOutputByWl(wl_output* /*wlOutput*/) { return nullptr; }
const WaylandOutput* WaylandConnection::findOutputByWl(wl_output* /*wlOutput*/) const { return nullptr; }
wl_output* WaylandConnection::outputForSurface(wl_surface* /*surface*/) const noexcept { return nullptr; }
void WaylandConnection::registerSurfaceOutput(wl_surface* /*surface*/, wl_output* /*output*/) {}
void WaylandConnection::notifySurfaceOutputEnter(wl_surface* /*surface*/, wl_output* /*output*/) {}
void WaylandConnection::notifySurfaceOutputLeave(wl_surface* /*surface*/, wl_output* /*output*/) {}
void WaylandConnection::unregisterSurface(wl_surface* surface) { m_seatHandler.forgetSurface(surface); }

wl_surface* WaylandConnection::lastPointerSurface() const noexcept { return m_seatHandler.lastPointerSurface(); }
wl_surface* WaylandConnection::lastKeyboardSurface() const noexcept { return m_seatHandler.lastKeyboardSurface(); }
std::uint32_t WaylandConnection::keyboardModifiers() const noexcept { return m_seatHandler.keyboardModifiers(); }
bool WaylandConnection::hasPointerPosition() const noexcept { return m_seatHandler.hasPointerPosition(); }
double WaylandConnection::lastPointerX() const noexcept { return m_seatHandler.lastPointerX(); }
double WaylandConnection::lastPointerY() const noexcept { return m_seatHandler.lastPointerY(); }
WaylandSeat::InputSource WaylandConnection::lastInputSource() const noexcept { return m_seatHandler.lastInputSource(); }
WaylandSeat::LockKeysState WaylandConnection::keyboardLockKeysState() const { return m_seatHandler.lockKeysState(); }
std::uint32_t WaylandConnection::lastInputSerial() const noexcept { return m_seatHandler.lastSerial(); }
double WaylandConnection::userIdleSeconds() const noexcept { return m_seatHandler.userIdleSeconds(); }

#include "clipboard.h"

#include "wayland/wayland_connection.h"
#include "win32/platform.h"
#include "win32/windows_headers.h"

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <shellapi.h>

#include <cstring>
#include <utility>

namespace carnet {
namespace {

// Opens the clipboard, which another program may be holding for a moment.
class OpenedClipboard {
public:
  explicit OpenedClipboard(HWND window) {
    for (int attempt = 0; attempt < 10 && !m_open; ++attempt) {
      if (attempt > 0) {
        Sleep(5);
      }
      m_open = OpenClipboard(window) != FALSE;
    }
  }
  ~OpenedClipboard() {
    if (m_open) {
      CloseClipboard();
    }
  }
  OpenedClipboard(const OpenedClipboard&) = delete;
  OpenedClipboard& operator=(const OpenedClipboard&) = delete;
  explicit operator bool() const { return m_open; }

private:
  bool m_open = false;
};

std::string bytesOf(UINT format) {
  std::string bytes;
  if (HANDLE handle = GetClipboardData(format)) {
    if (const void* data = GlobalLock(handle)) {
      bytes.assign(static_cast<const char*>(data), GlobalSize(handle));
      GlobalUnlock(handle);
    }
  }
  return bytes;
}

UINT pngFormat() {
  static const UINT format = RegisterClipboardFormatW(L"PNG");
  return format;
}

std::vector<std::string> copiedFiles() {
  std::vector<std::string> files;
  if (HANDLE handle = GetClipboardData(CF_HDROP)) {
    const auto drop = static_cast<HDROP>(handle);
    const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
    for (UINT i = 0; i < count; ++i) {
      std::wstring path(DragQueryFileW(drop, i, nullptr, 0) + 1, L'\0');
      path.resize(DragQueryFileW(drop, i, path.data(), static_cast<UINT>(path.size())));
      files.push_back(win32::utf8(path));
    }
  }
  return files;
}

// Saves a device-independent bitmap, which is a BMP file without its file header, as PNG.
std::string pngFromDib(const std::string& dib) {
  BITMAPINFOHEADER info{};
  if (dib.size() < sizeof(info)) {
    return {};
  }
  std::memcpy(&info, dib.data(), sizeof(info));
  std::size_t colors = info.biClrUsed;
  if (colors == 0 && info.biBitCount <= 8) {
    colors = std::size_t{1} << info.biBitCount;
  }
  // Only the oldest header keeps its color masks after it.
  const std::size_t masks = info.biSize == sizeof(BITMAPINFOHEADER) && info.biCompression == BI_BITFIELDS ? 12 : 0;
  const std::size_t offset = info.biSize + masks + colors * sizeof(RGBQUAD);
  if (offset >= dib.size()) {
    return {};
  }
  BITMAPFILEHEADER header{};
  header.bfType = 0x4D42; // "BM"
  header.bfSize = static_cast<DWORD>(sizeof(header) + dib.size());
  header.bfOffBits = static_cast<DWORD>(sizeof(header) + offset);

  std::string png;
  GdkPixbufLoader* loader = gdk_pixbuf_loader_new();
  const bool written =
      gdk_pixbuf_loader_write(loader, reinterpret_cast<const guchar*>(&header), sizeof(header), nullptr)
      && gdk_pixbuf_loader_write(loader, reinterpret_cast<const guchar*>(dib.data()), dib.size(), nullptr);
  const bool closed = gdk_pixbuf_loader_close(loader, nullptr) != FALSE;
  if (GdkPixbuf* picture = written && closed ? gdk_pixbuf_loader_get_pixbuf(loader) : nullptr) {
    gchar* data = nullptr;
    gsize size = 0;
    if (gdk_pixbuf_save_to_buffer(picture, &data, &size, "png", nullptr, nullptr)) {
      png.assign(data, size);
      g_free(data);
    }
  }
  g_object_unref(loader);
  return png;
}

} // namespace

void Clipboard::start() {}
void Clipboard::onGlobal(wl_registry*, std::uint32_t, std::string_view, std::uint32_t) {}
void Clipboard::releaseGlobals() { win32::setFileDropCallback({}); }

std::optional<std::string> Clipboard::clipboardText() {
  if (!IsClipboardFormatAvailable(CF_UNICODETEXT)) {
    return std::nullopt;
  }
  const OpenedClipboard clipboard(win32::windowHandle(m_connection.lastKeyboardSurface()));
  HANDLE handle = clipboard ? GetClipboardData(CF_UNICODETEXT) : nullptr;
  const auto* data = handle ? static_cast<const wchar_t*>(GlobalLock(handle)) : nullptr;
  if (!data) {
    return std::nullopt;
  }
  auto text = win32::utf8({data, wcsnlen(data, GlobalSize(handle) / sizeof(wchar_t))});
  GlobalUnlock(handle);
  // Notes use plain line feeds.
  for (std::size_t at = 0; (at = text.find("\r\n", at)) != std::string::npos; ++at) {
    text.erase(at, 1);
  }
  return text;
}

void Clipboard::setClipboardText(std::string text) {
  std::string lines;
  lines.reserve(text.size());
  for (std::size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '\n' && (i == 0 || text[i - 1] != '\r')) {
      lines += '\r';
    }
    lines += text[i];
  }
  const auto wide = win32::wide(lines);
  const std::size_t bytes = (wide.size() + 1) * sizeof(wchar_t);
  HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
  if (!memory) {
    return;
  }
  std::memcpy(GlobalLock(memory), wide.c_str(), bytes);
  GlobalUnlock(memory);
  const OpenedClipboard clipboard(win32::windowHandle(m_connection.lastKeyboardSurface()));
  // On success the clipboard owns the memory.
  if (!clipboard || !EmptyClipboard() || !SetClipboardData(CF_UNICODETEXT, memory)) {
    GlobalFree(memory);
  }
}

void Clipboard::requestClipboardText(std::function<void(std::optional<std::string>)> callback) {
  callback(clipboardText());
}

bool Clipboard::hasPicture() const {
  // Programs that copy text along with a rendering of it, such as Excel, mean the text.
  return IsClipboardFormatAvailable(CF_HDROP)
         || (!IsClipboardFormatAvailable(CF_UNICODETEXT)
             && (IsClipboardFormatAvailable(pngFormat()) || IsClipboardFormatAvailable(CF_DIB)));
}

void Clipboard::requestPicture(std::function<void(std::optional<Picture>)> callback) {
  Picture picture;
  if (const OpenedClipboard clipboard(win32::windowHandle(m_connection.lastKeyboardSurface())); clipboard) {
    picture.files = copiedFiles();
    if (picture.files.empty()) {
      picture.bytes = bytesOf(pngFormat()); // keeps transparency
    }
    if (picture.files.empty() && picture.bytes.empty()) {
      picture.bytes = pngFromDib(bytesOf(CF_DIB));
    }
  }
  callback(picture.files.empty() && picture.bytes.empty() ? std::nullopt : std::optional(std::move(picture)));
}

void Clipboard::setOnDrop(std::function<void(Picture, float x, float y)> callback) {
  if (!callback) {
    win32::setFileDropCallback({});
    return;
  }
  win32::setFileDropCallback([callback = std::move(callback)](std::vector<std::string> files, float x, float y) {
    callback(Picture{.bytes = {}, .files = std::move(files)}, x, y);
  });
}

} // namespace carnet

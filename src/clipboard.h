#pragma once

#include "core/text_clipboard.h"
#include "wayland/wayland_extension.h"

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>
#include <wayland-client.h>

class WaylandConnection;

namespace carnet {

// A picture offered by the clipboard or a drop: its bytes, or the files it names.
struct Picture {
  std::string bytes;              // the picture itself (image/png, ...)
  std::vector<std::string> files; // local files from text/uri-list
};

class Clipboard final : public WaylandExtension, public TextClipboard {
public:
  explicit Clipboard(WaylandConnection& connection) : m_connection(connection) {}
  void start();
  void onGlobal(wl_registry*, std::uint32_t name, std::string_view interface, std::uint32_t) override;
  void releaseGlobals() override;

  std::optional<std::string> clipboardText() override;
  void setClipboardText(std::string text) override;
  void requestClipboardText(std::function<void(std::optional<std::string>)> callback) override;

  // Whether the clipboard holds a picture or files (copied in an image viewer or file manager).
  bool hasPicture() const;
  void requestPicture(std::function<void(std::optional<Picture>)> callback);
  // Pictures and files dropped on the window, with the drop's surface position.
#ifdef _WIN32
  void setOnDrop(std::function<void(Picture, float x, float y)> callback);

private:
  WaylandConnection& m_connection;
#else
  void setOnDrop(std::function<void(Picture, float x, float y)> callback) { m_onDrop = std::move(callback); }

private:
  struct Offer {
    int text = -1;     // best plain-text type, as an index into the text types
    std::string image; // an image/... type, if any
    bool uris = false; // text/uri-list
  };
  void forgetOffer(wl_data_offer* offer);
  void receive(wl_data_offer* offer, const Offer& types, std::function<void(std::optional<Picture>)> callback);
  WaylandConnection& m_connection;
  wl_data_device_manager* m_manager = nullptr;
  wl_data_device* m_device = nullptr;
  wl_data_source* m_source = nullptr;
  wl_data_offer* m_selection = nullptr;
  std::map<wl_data_offer*, Offer> m_offers;
  std::string m_text;
  std::uint32_t m_version = 1;
  wl_data_offer* m_drag = nullptr; // the offer being dragged over the window
  float m_dragX = 0.0F;
  float m_dragY = 0.0F;
  std::function<void(Picture, float, float)> m_onDrop;
#endif
};

} // namespace carnet

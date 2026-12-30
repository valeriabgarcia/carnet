#pragma once

#include <functional>
#include <optional>
#include <string>
#include <vector>

typedef struct _XdpPortal XdpPortal;

namespace carnet {

// The system's file chooser: the desktop portal on Linux, the common dialog on Windows.
class FileDialog {
public:
  enum class Kind { Folder, Pictures }; // one folder, or any number of picture files
  using Callback = std::function<void(std::vector<std::string> paths)>;

  FileDialog() = default;
  ~FileDialog();
  FileDialog(const FileDialog&) = delete;
  FileDialog& operator=(const FileDialog&) = delete;

  // Calls back later with what was chosen, or not at all when the user cancels. The callback may
  // outlive this object. Returns why no chooser could be shown, if so.
  std::optional<std::string> open(Kind kind, const char* title, Callback callback);

private:
#ifndef _WIN32
  XdpPortal* m_portal = nullptr;
#endif
};

} // namespace carnet

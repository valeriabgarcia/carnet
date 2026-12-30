#include "file_dialog.h"

#include "core/deferred_call.h"
#include "win32/platform.h"
#include "win32/windows_headers.h"

#include <shobjidl.h>

#include <memory>
#include <utility>

namespace carnet {
namespace {

struct Release {
  void operator()(IUnknown* object) const { object->Release(); }
};
template <typename T> using Com = std::unique_ptr<T, Release>;

std::vector<std::string> choose(FileDialog::Kind kind, const std::string& title) {
  std::vector<std::string> paths;
  IFileOpenDialog* created = nullptr;
  if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_IFileOpenDialog,
                              reinterpret_cast<void**>(&created)))) {
    return paths;
  }
  const Com<IFileOpenDialog> dialog(created);
  DWORD options = 0;
  dialog->GetOptions(&options);
  dialog->SetOptions(options | FOS_FORCEFILESYSTEM | (kind == FileDialog::Kind::Folder ? FOS_PICKFOLDERS : FOS_ALLOWMULTISELECT));
  dialog->SetTitle(win32::wide(title).c_str());
  if (kind == FileDialog::Kind::Pictures) {
    static constexpr COMDLG_FILTERSPEC pictures{L"Pictures", L"*.png;*.jpg;*.jpeg;*.gif;*.webp;*.bmp;*.svg;*.avif"};
    dialog->SetFileTypes(1, &pictures);
  }
  IShellItemArray* results = nullptr;
  // The active window owns the dialog, so it stays in front and the window waits for it.
  if (dialog->Show(GetActiveWindow()) != S_OK || FAILED(dialog->GetResults(&results))) {
    return paths;
  }
  const Com<IShellItemArray> items(results);
  DWORD count = 0;
  items->GetCount(&count);
  for (DWORD i = 0; i < count; ++i) {
    IShellItem* entry = nullptr;
    if (FAILED(items->GetItemAt(i, &entry))) {
      continue;
    }
    const Com<IShellItem> item(entry);
    PWSTR path = nullptr;
    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
      paths.push_back(win32::utf8(path));
      CoTaskMemFree(path);
    }
  }
  return paths;
}

} // namespace

FileDialog::~FileDialog() = default;

std::optional<std::string> FileDialog::open(Kind kind, const char* title, Callback callback) {
  // Later: the dialog runs a message loop of its own, which must not start inside a click handler.
  DeferredCall::callLater([kind, title = std::string(title), callback = std::move(callback)] {
    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    auto paths = choose(kind, title);
    if (SUCCEEDED(initialized)) {
      CoUninitialize();
    }
    if (!paths.empty()) {
      callback(std::move(paths));
    }
  });
  return std::nullopt;
}

} // namespace carnet

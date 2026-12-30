#include "file_dialog.h"

#include <libportal/portal.h>

#include <memory>
#include <utility>

namespace carnet {

FileDialog::~FileDialog() { g_clear_object(&m_portal); }

std::optional<std::string> FileDialog::open(Kind kind, const char* title, Callback callback) {
  if (!m_portal) {
    GError* error = nullptr;
    m_portal = xdp_portal_initable_new(&error);
    if (!m_portal) {
      std::string message = error ? error->message : "The desktop file chooser is unavailable.";
      g_clear_error(&error);
      return message;
    }
  }
  GVariant* filters = kind == Kind::Folder ? nullptr : g_variant_new_parsed(
      "[('Pictures', [(uint32 1, 'image/png'), (uint32 1, 'image/jpeg'), (uint32 1, 'image/gif'),"
      " (uint32 1, 'image/webp'), (uint32 1, 'image/bmp'), (uint32 1, 'image/svg+xml'), (uint32 1, 'image/avif')])]");
  xdp_portal_open_file(
      m_portal, nullptr, title, filters, nullptr, nullptr,
      kind == Kind::Folder ? XDP_OPEN_FILE_FLAG_DIRECTORY : XDP_OPEN_FILE_FLAG_MULTIPLE, nullptr,
      +[](GObject* portal, GAsyncResult* result, gpointer data) {
        const std::unique_ptr<Callback> callback(static_cast<Callback*>(data));
        GError* error = nullptr;
        GVariant* response = xdp_portal_open_file_finish(XDP_PORTAL(portal), result, &error);
        g_clear_error(&error);
        if (!response) {
          return;
        }
        std::vector<std::string> paths;
        if (GVariant* uris = g_variant_lookup_value(response, "uris", G_VARIANT_TYPE_STRING_ARRAY)) {
          for (gsize i = 0; i < g_variant_n_children(uris); ++i) {
            const char* uri = nullptr;
            g_variant_get_child(uris, i, "&s", &uri);
            if (char* path = g_filename_from_uri(uri, nullptr, nullptr)) {
              paths.emplace_back(path);
              g_free(path);
            }
          }
          g_variant_unref(uris);
        }
        g_variant_unref(response);
        if (!paths.empty()) {
          (*callback)(std::move(paths));
        }
      },
      new Callback(std::move(callback)));
  return std::nullopt;
}

} // namespace carnet

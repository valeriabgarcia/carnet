#include "attachments.h"

#include <glib.h>
#include <json-glib/json-glib.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <ctime>
#include <format>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace fs = std::filesystem;

namespace carnet::attach {
namespace {

constexpr std::size_t maxPictureBytes = 100U * 1024 * 1024;

std::string lower(std::string_view text) {
  std::string out(text);
  std::ranges::transform(out, out.begin(), [](unsigned char c) { return static_cast<char>(g_ascii_tolower(c)); });
  return out;
}

std::string folded(std::string_view text) {
  gchar* key = g_utf8_casefold(text.data(), static_cast<gssize>(text.size()));
  std::string out = key ? key : "";
  g_free(key);
  return out;
}

std::string fileNameOf(std::string_view path) { return std::string(path.substr(path.rfind('/') + 1)); }

std::string parentOf(std::string_view path) {
  const auto slash = path.rfind('/');
  return slash == std::string_view::npos ? std::string{} : std::string(path.substr(0, slash));
}

std::string join(std::string_view folder, std::string_view name) {
  return folder.empty() ? std::string(name) : std::string(folder) + "/" + std::string(name);
}

// A vault path from `path`, or nothing if it leaves the vault or names no file there.
std::optional<std::string> inside(const Vault& vault, const fs::path& path) {
  const auto normal = path.lexically_normal();
  if (normal.empty() || normal.is_absolute() || *normal.begin() == "..") {
    return std::nullopt;
  }
  std::error_code error;
  if (!fs::is_regular_file(vault.absolute(normal.generic_string()), error)) {
    return std::nullopt;
  }
  return normal.generic_string();
}

// Characters Obsidian keeps out of file names, so links to them work.
std::string safeName(std::string_view name) {
  std::string out;
  for (const char c : name) {
    out += std::string_view("*\"\\/<>:|?#^[]").find(c) == std::string_view::npos && static_cast<unsigned char>(c) >= 0x20 ? c : '-';
  }
  while (!out.empty() && (out.front() == '.' || out.front() == ' ')) {
    out.erase(0, 1);
  }
  return out.empty() ? std::string("image") : out;
}

} // namespace

Settings readSettings(const Vault& vault) {
  Settings settings;
  JsonParser* parser = json_parser_new();
  const auto path = vault.absolute(".obsidian/app.json");
  if (json_parser_load_from_file(parser, path.string().c_str(), nullptr)) {
    if (JsonNode* root = json_parser_get_root(parser); root && JSON_NODE_HOLDS_OBJECT(root)) {
      JsonObject* object = json_node_get_object(root);
      // Only an explicit setting moves pictures out of Images, an explicit "/" (top level) included.
      if (const char* folder = json_object_get_string_member_with_default(object, "attachmentFolderPath", nullptr)) {
        settings.folder = *folder ? folder : "/";
      }
      settings.markdownLinks = json_object_get_boolean_member_with_default(object, "useMarkdownLinks", false);
      if (const char* format = json_object_get_string_member_with_default(object, "newLinkFormat", nullptr)) {
        settings.linkFormat = format;
      }
    }
  }
  g_object_unref(parser);
  return settings;
}

bool isImage(std::string_view path) {
  const auto dot = path.rfind('.');
  if (dot == std::string_view::npos || path.find('/', dot) != std::string_view::npos) {
    return false;
  }
  static constexpr std::array kinds{"png", "jpg", "jpeg", "gif", "webp", "bmp", "svg", "avif"};
  const auto extension = lower(path.substr(dot + 1));
  return std::ranges::find(kinds, extension) != kinds.end();
}

std::string sniff(std::string_view bytes) {
  if (bytes.starts_with("\x89PNG\r\n\x1a\n")) {
    return "png";
  }
  if (bytes.starts_with("\xff\xd8\xff")) {
    return "jpg";
  }
  if (bytes.starts_with("GIF87a") || bytes.starts_with("GIF89a")) {
    return "gif";
  }
  if (bytes.size() >= 12 && bytes.starts_with("RIFF") && bytes.substr(8, 4) == "WEBP") {
    return "webp";
  }
  if (bytes.starts_with("BM") && bytes.size() > 26) {
    return "bmp";
  }
  if (bytes.size() >= 12 && bytes.substr(4, 4) == "ftyp" && (bytes.substr(8, 4) == "avif" || bytes.substr(8, 4) == "avis")) {
    return "avif";
  }
  auto head = bytes.substr(0, 1024);
  head.remove_prefix(std::min(head.find_first_not_of(" \t\r\n\xef\xbb\xbf"), head.size()));
  if ((head.starts_with("<svg") || head.starts_with("<?xml") || head.starts_with("<!--")) && head.find("<svg") != std::string_view::npos) {
    return "svg";
  }
  return {};
}

std::optional<Size> parseSize(std::string_view text) {
  Size size;
  const auto x = text.find('x');
  const auto read = [](std::string_view digits, int& out) {
    if (digits.empty() || digits.size() > 5) {
      return false;
    }
    const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), out);
    return error == std::errc{} && end == digits.data() + digits.size() && out > 0;
  };
  if (!read(text.substr(0, x), size.width)) {
    return std::nullopt;
  }
  if (x != std::string_view::npos && !read(text.substr(x + 1), size.height)) {
    return std::nullopt;
  }
  return size;
}

std::string folderFor(const Settings& settings, std::string_view note) {
  std::string_view folder = settings.folder;
  while (folder.size() > 1 && folder.back() == '/') {
    folder.remove_suffix(1);
  }
  if (folder.empty() || folder == "/") {
    return {};
  }
  if (folder == "." || folder.starts_with("./")) {
    const auto rest = folder.size() > 2 ? folder.substr(2) : std::string_view{};
    auto path = (fs::path(parentOf(note)) / rest).lexically_normal().generic_string();
    while (!path.empty() && (path.back() == '/' || path == ".")) {
      path.pop_back();
    }
    return path.starts_with("..") ? std::string{} : path;
  }
  auto path = fs::path(folder).relative_path().lexically_normal().generic_string();
  return path.starts_with("..") || path == "." ? std::string{} : path;
}

std::string pastedName(std::string_view extension) {
  const std::time_t now = std::time(nullptr);
  std::tm local{};
  localtime_r(&now, &local);
  std::array<char, 32> stamp{};
  std::strftime(stamp.data(), stamp.size(), "%Y%m%d%H%M%S", &local);
  return std::format("Pasted image {}.{}", stamp.data(), extension);
}

std::string freePath(const Vault& vault, std::string_view folder, std::string_view fileName) {
  const auto dot = fileName.rfind('.');
  const auto stem = fileName.substr(0, dot == 0 ? fileName.size() : dot);
  const auto extension = dot == 0 || dot == std::string_view::npos ? std::string_view{} : fileName.substr(dot);
  for (int i = 0;; ++i) {
    const auto path = join(folder, std::format("{}{}{}", stem, i ? std::format(" {}", i) : "", extension));
    std::error_code error;
    if (!fs::exists(vault.absolute(path), error)) {
      return path;
    }
  }
}

std::string store(Vault& vault, const Settings& settings, std::string_view note, std::string_view fileName,
                  std::string_view bytes) {
  if (bytes.size() > maxPictureBytes) {
    throw std::runtime_error("the picture is larger than 100 MB");
  }
  const auto path = freePath(vault, folderFor(settings, note), safeName(fileName));
  vault.write(path, bytes);
  vault.scan();
  return path;
}

std::string bringIn(Vault& vault, const Settings& settings, std::string_view note, const fs::path& file) {
  std::error_code error;
  const auto real = fs::canonical(file, error);
  if (error || !fs::is_regular_file(real, error)) {
    throw std::runtime_error(std::format("“{}” is not a file", file.filename().string()));
  }
  const auto root = fs::canonical(vault.root(), error);
  if (!error) {
    const auto relative = real.lexically_relative(root);
    if (!relative.empty() && *relative.begin() != ".." && !relative.is_absolute()
        && !relative.generic_string().starts_with(".")) {
      vault.scan();
      return relative.generic_string(); // already in the vault: linked where it is
    }
  }
  if (fs::file_size(real, error) > maxPictureBytes) {
    throw std::runtime_error("the picture is larger than 100 MB");
  }
  std::ifstream in(real, std::ios::binary);
  const std::string bytes{std::istreambuf_iterator<char>(in), {}};
  if (!in && !in.eof()) {
    throw std::runtime_error(std::format("could not read “{}”", real.filename().string()));
  }
  return store(vault, settings, note, real.filename().string(), bytes);
}

std::string encode(std::string_view path) {
  std::string out;
  for (const char c : path) {
    const auto byte = static_cast<unsigned char>(c);
    if (g_ascii_isalnum(c) || std::string_view("-._~/!$&'*+,;=:@").find(c) != std::string_view::npos) {
      out += c;
    } else {
      out += std::format("%{:02X}", byte);
    }
  }
  return out;
}

std::string decode(std::string_view path) {
  const std::string text(path);
  char* decoded = g_uri_unescape_string(text.c_str(), nullptr);
  std::string out = decoded ? decoded : text;
  g_free(decoded);
  return out;
}

std::string embed(const Vault& vault, const Settings& settings, std::string_view note, std::string_view file) {
  const auto name = fileNameOf(file);
  std::string link;
  if (settings.linkFormat == "relative") {
    link = fs::path(file).lexically_relative(fs::path(parentOf(note)).empty() ? fs::path(".") : fs::path(parentOf(note)))
               .generic_string();
  } else if (settings.linkFormat == "absolute") {
    link = std::string(file);
  } else {
    // Shortest: the name alone while no other file in the vault has it.
    const auto key = folded(name);
    const auto same = std::ranges::count_if(vault.entries(), [&](const Entry& entry) {
      return !entry.folder && folded(fileNameOf(entry.path)) == key;
    });
    link = same > 1 ? std::string(file) : name;
  }
  return settings.markdownLinks ? std::format("![]({})", encode(link)) : std::format("![[{}]]", link);
}

std::optional<std::string> resolve(const Vault& vault, std::string_view note, std::string_view target) {
  std::string wanted(target);
  if (wanted.size() > 1 && wanted.front() == '<' && wanted.back() == '>') {
    wanted = wanted.substr(1, wanted.size() - 2);
  }
  if (wanted.empty() || wanted.find("://") != std::string::npos || wanted.starts_with("data:")
      || wanted.starts_with("mailto:")) {
    return std::nullopt;
  }
  wanted = decode(wanted);
  if (wanted.starts_with('/')) {
    return inside(vault, fs::path(wanted).relative_path());
  }
  if (auto found = inside(vault, fs::path(parentOf(note)) / wanted)) {
    return found;
  }
  if (auto found = inside(vault, fs::path(wanted))) {
    return found;
  }
  const auto byName = vault.resolve(wanted);
  return byName && isImage(*byName) ? byName : std::nullopt;
}

} // namespace carnet::attach

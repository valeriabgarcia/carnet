#include "vault.h"

#include <glib.h>
#include <json-glib/json-glib.h>

#include <algorithm>
#include <chrono>
#include <ctime>
#include <format>
#include <fstream>
#include <functional>
#include <sstream>
#include <stdexcept>

namespace fs = std::filesystem;

namespace carnet {
namespace {

std::string lower(std::string_view text) {
  gchar* folded = g_utf8_casefold(text.data(), static_cast<gssize>(text.size()));
  std::string out = folded ? folded : "";
  g_free(folded);
  return out;
}

std::string collationKey(std::string_view text) {
  gchar* key = g_utf8_collate_key_for_filename(text.data(), static_cast<gssize>(text.size()));
  std::string out = key ? key : "";
  g_free(key);
  return out;
}

bool hidden(const fs::path& name) {
  const auto text = name.filename().string();
  return text.empty() || text.front() == '.';
}

// Whether both names are one file on a disk that ignores case.
bool sameNameInOtherCase(const fs::path& a, const fs::path& b) {
  std::error_code error;
  return lower(a.filename().string()) == lower(b.filename().string()) && fs::equivalent(a, b, error);
}

std::string relPath(const fs::path& root, const fs::path& path) {
  return fs::relative(path, root).generic_string();
}

std::string withoutExtension(std::string_view path) {
  if (path.ends_with(".md")) {
    return std::string(path.substr(0, path.size() - 3));
  }
  return std::string(path);
}

// Every [[target]] in a note: the part before '|' or '#'.
struct LinkTarget {
  std::string target;
  bool embed;
};

std::vector<LinkTarget> linkTargets(std::string_view text) {
  std::vector<LinkTarget> out;
  std::size_t at = 0;
  while ((at = text.find("[[", at)) != std::string_view::npos) {
    const auto end = text.find("]]", at + 2);
    if (end == std::string_view::npos) {
      break;
    }
    auto target = text.substr(at + 2, end - at - 2);
    target = target.substr(0, std::min(target.find('|'), target.find('#')));
    if (target.find('\n') == std::string_view::npos) {
      out.push_back({std::string(target), at > 0 && text[at - 1] == '!'});
    }
    at = end + 2;
  }
  return out;
}

JsonNode* readJson(const fs::path& path) {
  JsonParser* parser = json_parser_new();
  JsonNode* root = nullptr;
  if (json_parser_load_from_file(parser, path.string().c_str(), nullptr)) {
    if (JsonNode* node = json_parser_get_root(parser)) {
      root = json_node_copy(node);
    }
  }
  g_object_unref(parser);
  return root;
}

std::string memberString(JsonObject* object, const char* name) {
  if (!object || !json_object_has_member(object, name)) {
    return {};
  }
  JsonNode* node = json_object_get_member(object, name);
  return JSON_NODE_HOLDS_VALUE(node) && json_node_get_value_type(node) == G_TYPE_STRING
             ? std::string(json_node_get_string(node))
             : std::string{};
}

void collectBookmarks(JsonArray* items, std::vector<Bookmark>& out) {
  if (!items) {
    return;
  }
  for (guint i = 0; i < json_array_get_length(items); ++i) {
    JsonNode* node = json_array_get_element(items, i);
    if (!JSON_NODE_HOLDS_OBJECT(node)) {
      continue;
    }
    JsonObject* item = json_node_get_object(node);
    const auto type = memberString(item, "type");
    if (type == "group") {
      if (json_object_has_member(item, "items")) {
        collectBookmarks(json_object_get_array_member(item, "items"), out);
      }
      continue;
    }
    out.push_back({type, memberString(item, "path"), memberString(item, "title"), memberString(item, "query")});
  }
}

} // namespace

std::string vaultName(const fs::path& root) {
  auto name = root.filename().string();
  return name.empty() ? root.parent_path().filename().string() : name;
}

std::string noteName(std::string_view path) {
  const auto slash = path.rfind('/');
  auto name = std::string(slash == std::string_view::npos ? path : path.substr(slash + 1));
  return withoutExtension(name);
}

Vault::Vault(fs::path root) : m_root(std::move(root)) {}

void Vault::scan() {
  m_entries.clear();
  std::function<void(const fs::path&, int)> walk = [&](const fs::path& folder, int depth) {
    std::vector<fs::directory_entry> folders;
    std::vector<fs::directory_entry> files;
    std::error_code error;
    for (const auto& entry : fs::directory_iterator(folder, fs::directory_options::skip_permission_denied, error)) {
      if (hidden(entry.path())) {
        continue;
      }
      (entry.is_directory(error) ? folders : files).push_back(entry);
    }
    const auto byName = [](const fs::directory_entry& a, const fs::directory_entry& b) {
      return collationKey(lower(a.path().filename().string())) < collationKey(lower(b.path().filename().string()));
    };
    std::ranges::sort(folders, byName);
    std::ranges::sort(files, byName);
    for (const auto& entry : folders) {
      m_entries.push_back({relPath(m_root, entry.path()), entry.path().filename().string(), true, depth, {}});
      walk(entry.path(), depth + 1);
    }
    for (const auto& entry : files) {
      const auto file = entry.path().filename().string();
      const auto extension = entry.path().extension().string();
      Entry item{relPath(m_root, entry.path()), file, false, depth, {}};
      if (extension == ".md") {
        item.name = entry.path().stem().string();
      } else {
        item.name = entry.path().stem().string();
        item.kind = extension.size() > 1 ? extension.substr(1) : extension;
      }
      m_entries.push_back(std::move(item));
    }
  };
  walk(m_root, 0);
}

std::uint64_t Vault::fingerprint() const {
  std::uint64_t hash = 1469598103934665603ULL;
  const auto mix = [&hash](std::uint64_t value) {
    hash ^= value;
    hash *= 1099511628211ULL;
  };
  std::error_code error;
  for (auto it = fs::recursive_directory_iterator(m_root, fs::directory_options::skip_permission_denied, error);
       it != fs::recursive_directory_iterator(); it.increment(error)) {
    if (error) {
      break;
    }
    if (hidden(it->path())) {
      if (it->is_directory(error)) {
        it.disable_recursion_pending();
      }
      continue;
    }
    mix(std::hash<std::string>{}(it->path().string()));
    if (it->is_regular_file(error)) {
      mix(static_cast<std::uint64_t>(it->file_size(error)));
      mix(static_cast<std::uint64_t>(it->last_write_time(error).time_since_epoch().count()));
    }
  }
  return hash;
}

fs::path Vault::absolute(std::string_view path) const {
  return m_root / fs::path(std::string(path));
}

bool Vault::exists(std::string_view path) const {
  std::error_code error;
  return fs::exists(absolute(path), error);
}

std::string Vault::read(std::string_view path) const {
  gchar* contents = nullptr;
  gsize length = 0;
  GError* error = nullptr;
  if (!g_file_get_contents(absolute(path).string().c_str(), &contents, &length, &error)) {
    std::string message = error ? error->message : "could not read the note";
    g_clear_error(&error);
    throw std::runtime_error(message);
  }
  std::string text(contents, length);
  g_free(contents);
  return text;
}

void Vault::write(std::string_view path, std::string_view text) const {
  const auto file = absolute(path);
  std::error_code ignored;
  fs::create_directories(file.parent_path(), ignored);
  GError* error = nullptr;
  if (!g_file_set_contents_full(file.string().c_str(), text.data(), static_cast<gssize>(text.size()),
                                G_FILE_SET_CONTENTS_CONSISTENT, 0644, &error)) {
    std::string message = error ? error->message : "could not save the note";
    g_clear_error(&error);
    throw std::runtime_error(message);
  }
}

std::int64_t Vault::modified(std::string_view path) const {
  std::error_code error;
  const auto time = fs::last_write_time(absolute(path), error);
  return error ? 0 : static_cast<std::int64_t>(time.time_since_epoch().count());
}

std::string Vault::createNote(std::string_view folder, std::string_view base, std::string_view text) const {
  const std::string prefix = folder.empty() ? std::string{} : std::string(folder) + "/";
  for (int i = 0;; ++i) {
    const auto path = prefix + std::string(base) + (i ? std::format(" {}", i) : std::string{}) + ".md";
    if (!exists(path)) {
      write(path, text);
      return path;
    }
  }
}

std::string Vault::createFolder(std::string_view parent, std::string_view base) const {
  const std::string prefix = parent.empty() ? std::string{} : std::string(parent) + "/";
  for (int i = 0;; ++i) {
    const auto path = prefix + std::string(base) + (i ? std::format(" {}", i) : std::string{});
    if (!exists(path)) {
      fs::create_directories(absolute(path));
      return path;
    }
  }
}

std::string Vault::rename(std::string_view path, std::string_view newName) const {
  if (newName.empty() || newName.find('/') != std::string_view::npos || newName.front() == '.') {
    throw std::runtime_error("That name cannot be used.");
  }
#ifdef _WIN32
  // A colon would write into a hidden stream of another file, and Windows drops trailing dots and spaces.
  if (newName.find_first_of("\\:*?\"<>|") != std::string_view::npos || newName.back() == '.' || newName.back() == ' ') {
    throw std::runtime_error("Windows does not allow that name.");
  }
#endif
  const auto from = absolute(path);
  const bool note = !fs::is_directory(from) && from.extension() == ".md";
  const auto to = from.parent_path() / (std::string(newName) + (note ? ".md" : ""));
  if (to == from) {
    return std::string(path);
  }
  // The same file under another case, on a case-insensitive disk, is free to take.
  if (fs::exists(to) && !sameNameInOtherCase(from, to)) {
    throw std::runtime_error("Something with that name already exists here.");
  }
  fs::rename(from, to);
  return relPath(m_root, to);
}

std::string Vault::move(std::string_view path, std::string_view folder) const {
  const auto from = absolute(path);
  const auto into = folder.empty() ? m_root : absolute(folder);
  const std::string item(path);
  const std::string target(folder);
  if (!fs::is_directory(into)) {
    throw std::runtime_error("That folder no longer exists.");
  }
  if (fs::is_directory(from) && (target == item || target.starts_with(item + "/"))) {
    throw std::runtime_error("A folder cannot go inside itself.");
  }
  const auto to = into / from.filename();
  if (to == from) {
    return item;
  }
  if (fs::exists(to)) {
    throw std::runtime_error("Something with that name is already in that folder.");
  }
  fs::rename(from, to);
  return relPath(m_root, to);
}

void Vault::trash(std::string_view path) const {
  const auto from = absolute(path);
  const auto bin = m_root / ".trash";
  fs::create_directories(bin);
  auto to = bin / from.filename();
  for (int i = 1; fs::exists(to); ++i) {
    to = bin / std::format("{} {}{}", from.stem().string(), i, from.extension().string());
  }
  fs::rename(from, to);
}

std::optional<std::string> Vault::resolve(std::string_view target) const {
  std::string wanted(target);
  while (!wanted.empty() && wanted.back() == ' ') {
    wanted.pop_back();
  }
  if (wanted.empty()) {
    return std::nullopt;
  }
  const auto withMd = wanted.ends_with(".md") ? wanted : wanted + ".md";
  for (const auto& candidate : {wanted, withMd}) {
    for (const auto& entry : m_entries) {
      if (!entry.folder && entry.path == candidate) {
        return entry.path;
      }
    }
  }
  // Obsidian links by note name when it is unique; take the shallowest match otherwise.
  const auto name = lower(noteName(withMd));
  const Entry* best = nullptr;
  for (const auto& entry : m_entries) {
    if (!entry.folder && entry.kind.empty() && lower(entry.name) == name && (!best || entry.depth < best->depth)) {
      best = &entry;
    }
  }
  if (!best) {
    // Other files ([[games.tsv]], [[photo.png]]) link by their full file name, as in Obsidian.
    const auto file = lower(wanted.substr(wanted.rfind('/') + 1));
    for (const auto& entry : m_entries) {
      if (!entry.folder && !entry.kind.empty() && lower(entry.path.substr(entry.path.rfind('/') + 1)) == file
          && (!best || entry.depth < best->depth)) {
        best = &entry;
      }
    }
  }
  return best ? std::optional<std::string>(best->path) : std::nullopt;
}

std::vector<std::string> Vault::backlinks(std::string_view path) const {
  std::vector<std::string> out;
  for (const auto& entry : m_entries) {
    if (entry.folder || !entry.kind.empty() || entry.path == path) {
      continue;
    }
    std::string text;
    try {
      text = read(entry.path);
    } catch (const std::exception&) {
      continue;
    }
    for (const auto& link : linkTargets(text)) {
      if (const auto resolved = resolve(link.target); resolved && *resolved == path) {
        out.push_back(entry.path);
        break;
      }
    }
  }
  return out;
}

std::vector<BrokenLink> Vault::brokenLinks() const {
  std::vector<BrokenLink> out;
  for (const auto& entry : m_entries) {
    if (entry.folder || !entry.kind.empty()) {
      continue;
    }
    std::istringstream lines(read(entry.path));
    std::string line;
    for (int number = 1; std::getline(lines, line); ++number) {
      for (const auto& link : linkTargets(line)) {
        // [[#Heading]] points within the current note.
        if (link.target.empty()) {
          continue;
        }
        bool found = resolve(link.target).has_value();
        if (link.embed && !found) {
          // Non-Markdown attachments can also be embedded by filename.
          for (const auto& file : m_entries) {
            if (!file.folder && (file.path == link.target || fs::path(file.path).filename() == link.target)) {
              found = true;
              break;
            }
          }
        }
        if (!found) {
          out.push_back({entry.path, number, link.target, link.embed});
        }
      }
    }
  }
  return out;
}

std::vector<SearchHit> Vault::search(std::string_view query, std::size_t limit) const {
  std::vector<SearchHit> out;
  const auto needle = lower(query);
  if (needle.empty()) {
    return out;
  }
  for (const auto& entry : m_entries) {
    if (entry.folder || !entry.kind.empty()) {
      continue;
    }
    if (lower(entry.name).find(needle) != std::string::npos) {
      out.push_back({entry.path, 0, {}});
    }
    std::string text;
    try {
      text = read(entry.path);
    } catch (const std::exception&) {
      continue;
    }
    std::istringstream lines(text);
    std::string line;
    for (int number = 1; std::getline(lines, line); ++number) {
      if (lower(line).find(needle) != std::string::npos) {
        const auto first = line.find_first_not_of(" \t");
        out.push_back({entry.path, number, first == std::string::npos ? line : line.substr(first)});
        if (out.size() >= limit) {
          return out;
        }
      }
    }
  }
  return out;
}

std::vector<std::string> Vault::match(std::string_view query, std::size_t limit) const {
  const auto needle = lower(query);
  std::vector<std::pair<int, const Entry*>> ranked;
  for (const auto& entry : m_entries) {
    if (entry.folder) {
      continue;
    }
    const auto name = lower(entry.name);
    int score = -1;
    if (needle.empty()) {
      score = 3;
    } else if (name.starts_with(needle)) {
      score = 0;
    } else if (name.find(needle) != std::string::npos) {
      score = 1;
    } else if (lower(entry.path).find(needle) != std::string::npos) {
      score = 2;
    }
    if (score >= 0) {
      ranked.emplace_back(score, &entry);
    }
  }
  std::ranges::stable_sort(ranked, {}, &std::pair<int, const Entry*>::first);
  std::vector<std::string> out;
  for (const auto& [score, entry] : ranked) {
    if (out.size() >= limit) {
      break;
    }
    out.push_back(entry->path);
  }
  return out;
}

std::vector<Bookmark> Vault::bookmarks() const {
  std::vector<Bookmark> out;
  JsonNode* root = readJson(m_root / ".obsidian/bookmarks.json");
  if (!root) {
    return out;
  }
  if (JSON_NODE_HOLDS_OBJECT(root)) {
    JsonObject* object = json_node_get_object(root);
    if (json_object_has_member(object, "items")) {
      collectBookmarks(json_object_get_array_member(object, "items"), out);
    }
  }
  json_node_unref(root);
  return out;
}

bool Vault::bookmarked(std::string_view path) const {
  return std::ranges::any_of(bookmarks(), [path](const Bookmark& b) { return b.type == "file" && b.path == path; });
}

void Vault::setBookmarked(std::string_view path, bool on) const {
  // Edit the existing JSON tree, so groups and fields Carnet does not know stay as they are.
  const auto file = m_root / ".obsidian/bookmarks.json";
  JsonNode* root = readJson(file);
  if (!root || !JSON_NODE_HOLDS_OBJECT(root)) {
    if (root) {
      json_node_unref(root);
    }
    root = json_node_new(JSON_NODE_OBJECT);
    json_node_take_object(root, json_object_new());
  }
  JsonObject* object = json_node_get_object(root);
  if (!json_object_has_member(object, "items")) {
    json_object_set_array_member(object, "items", json_array_new());
  }
  JsonArray* items = json_object_get_array_member(object, "items");
  bool found = false;
  for (guint i = json_array_get_length(items); i-- > 0;) {
    JsonNode* node = json_array_get_element(items, i);
    if (!JSON_NODE_HOLDS_OBJECT(node)) {
      continue;
    }
    JsonObject* item = json_node_get_object(node);
    if (memberString(item, "type") == "file" && memberString(item, "path") == path) {
      found = true;
      if (!on) {
        json_array_remove_element(items, i);
      }
    }
  }
  if (on && !found) {
    JsonObject* item = json_object_new();
    json_object_set_string_member(item, "type", "file");
    json_object_set_int_member(item, "ctime", g_get_real_time() / 1000);
    json_object_set_string_member(item, "path", std::string(path).c_str());
    json_array_add_object_element(items, item);
  }
  JsonGenerator* generator = json_generator_new();
  json_generator_set_pretty(generator, TRUE);
  json_generator_set_indent(generator, 2);
  json_generator_set_root(generator, root);
  gsize length = 0;
  gchar* text = json_generator_to_data(generator, &length);
  write(".obsidian/bookmarks.json", std::string_view(text, length));
  g_free(text);
  g_object_unref(generator);
  json_node_unref(root);
}

} // namespace carnet

#include "cli.h"

#include "print_message.h"
#include "vault.h"

#include <glib.h>
#include <json-glib/json-glib.h>

#include <chrono>
#include <ctime>
#include <filesystem>
#include <format>
#include <limits>
#include <print>
#include <stdexcept>
#include <string>
#include <string_view>

namespace fs = std::filesystem;

namespace carnet {
namespace {

fs::path lastVault() {
  const auto settings = fs::path(g_get_user_state_dir()) / "carnet/settings.json";
  JsonParser* parser = json_parser_new();
  fs::path result;
  if (json_parser_load_from_file(parser, settings.string().c_str(), nullptr)) {
    JsonNode* node = json_parser_get_root(parser);
    if (node && JSON_NODE_HOLDS_OBJECT(node)) {
      JsonObject* object = json_node_get_object(node);
      if (json_object_has_member(object, "vaults")) {
        JsonNode* member = json_object_get_member(object, "vaults");
        if (JSON_NODE_HOLDS_ARRAY(member)) {
          JsonArray* vaults = json_node_get_array(member);
          if (json_array_get_length(vaults) > 0) {
            JsonNode* first = json_array_get_element(vaults, 0);
            if (JSON_NODE_HOLDS_VALUE(first) && json_node_get_value_type(first) == G_TYPE_STRING) {
              result = json_node_get_string(first);
            }
          }
        }
      }
    }
  }
  g_object_unref(parser);
  if (result.empty()) {
    throw std::runtime_error("no last vault in settings; specify --vault PATH");
  }
  return result;
}

std::string capturePath(const Vault& vault, std::string_view name) {
  fs::path path(name);
  if (path.empty() || path.is_absolute()) {
    throw std::runtime_error("note must be a relative name or path");
  }
  for (const auto& part : path) {
    const auto text = part.string();
    if (text.empty() || text == "." || text == ".." || text.front() == '.') {
      throw std::runtime_error("note must not contain hidden or parent directories");
    }
  }
  if (path.extension().empty()) {
    path += ".md";
  }
  if (path.extension() != ".md") {
    throw std::runtime_error("note must be a Markdown note");
  }
  // Vault::write accepts relative paths; do not follow an existing symlink out of the vault.
  fs::path component;
  for (const auto& part : path) {
    component /= part;
    if (fs::is_symlink(vault.absolute(component.generic_string()))) {
      throw std::runtime_error("note path must not contain symlinks");
    }
  }
  const auto wanted = path.generic_string();
  // A bare note name uses the same resolution as wikilinks.
  if (!path.has_parent_path()) {
    if (const auto existing = vault.resolve(wanted)) {
      component.clear();
      for (const auto& part : fs::path(*existing)) {
        component /= part;
        if (fs::is_symlink(vault.absolute(component.generic_string()))) {
          throw std::runtime_error("note path must not contain symlinks");
        }
      }
      return *existing;
    }
  }
  if (vault.exists(wanted) && !fs::is_regular_file(vault.absolute(wanted))) {
    throw std::runtime_error("note is not a regular file");
  }
  return wanted;
}

std::string timestamp() {
  const auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
  const auto local = *std::localtime(&now);
  char buffer[32];
  std::strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M", &local);
  return buffer;
}

bool tagHit(std::string_view line, std::string_view query) {
  // The vault search is case-insensitive; require a tag boundary after the query.
  const auto folded = [](std::string_view text) {
    gchar* value = g_utf8_casefold(text.data(), static_cast<gssize>(text.size()));
    std::string result(value);
    g_free(value);
    return result;
  };
  const auto text = folded(line);
  const auto needle = folded(query);
  for (auto at = text.find(needle); at != std::string::npos; at = text.find(needle, at + 1)) {
    const auto end = at + needle.size();
    const bool before = at == 0 || text[at - 1] == ' ' || text[at - 1] == '\t' || text[at - 1] == '(';
    const bool after = end == text.size() || !(g_ascii_isalnum(text[end]) || text[end] == '_'
                                               || text[end] == '-' || text[end] == '/'
                                               || static_cast<unsigned char>(text[end]) >= 0x80);
    if (before && after) {
      return true;
    }
  }
  return false;
}

void usage() {
  printMessage(stderr, "Usage: carnet capture [--vault PATH] [--note NAME] TEXT\n"
                       "       carnet search [--vault PATH] QUERY\n"
                       "       carnet backlinks [--vault PATH] NOTE\n"
                       "       carnet check-links [--vault PATH]");
}

} // namespace

int runCli(int argc, char* argv[]) {
  try {
    const std::string_view command = argv[1];
    fs::path root;
    std::string note = "Quick Notes";
    std::string argument;
    bool positional = false;
    for (int i = 2; i < argc; ++i) {
      const std::string_view token = argv[i];
      if (!positional && token == "--") {
        positional = true;
      } else if (!positional && token == "--vault" && i + 1 < argc) {
        root = argv[++i];
      } else if (!positional && token == "--note" && command == "capture" && i + 1 < argc) {
        note = argv[++i];
      } else if (!positional && token == "--help") {
        usage();
        return 0;
      } else if ((!positional && token.starts_with("--")) || !argument.empty()) {
        usage();
        return 2;
      } else {
        argument = token;
      }
    }
    if ((command == "check-links" && !argument.empty())
        || (command != "check-links" && argument.empty())) {
      usage();
      return 2;
    }
    if (root.empty()) {
      root = lastVault();
    }
    if (!fs::is_directory(root)) {
      throw std::runtime_error("vault is not a directory: " + root.string());
    }
    Vault vault(root);
    vault.scan();
    if (command == "capture") {
      if (argument.find_first_of("\r\n") != std::string::npos) {
        throw std::runtime_error("capture text must be one line");
      }
      const auto path = capturePath(vault, note);
      auto content = vault.exists(path) ? vault.read(path) : std::string{};
      if (!content.empty() && content.back() != '\n') {
        content += '\n';
      }
      content += std::format("- [{}] {}\n", timestamp(), argument);
      vault.write(path, content);
      printMessage(stdout, "{}", path); // the text is saved, whether or not this can be read
    } else if (command == "search") {
      for (const auto& hit : vault.search(argument, std::numeric_limits<std::size_t>::max())) {
        if (hit.line > 0 && (!argument.starts_with('#') || tagHit(hit.text, argument))) {
          std::println("{}:{}: {}", hit.path, hit.line, hit.text);
        }
      }
    } else if (command == "backlinks") {
      const auto target = vault.resolve(argument);
      if (!target) {
        throw std::runtime_error("note not found: " + argument);
      }
      for (const auto& path : vault.backlinks(*target)) {
        std::println("{}", path);
      }
    } else {
      const auto broken = vault.brokenLinks();
      for (const auto& link : broken) {
        std::println("{}:{}: missing {}[[{}]]", link.path, link.line, link.embed ? "!" : "", link.target);
      }
      return broken.empty() ? 0 : 1;
    }
    return 0;
  } catch (const std::exception& error) {
    printMessage(stderr, "carnet: {}", error.what());
    return 1;
  }
}

} // namespace carnet

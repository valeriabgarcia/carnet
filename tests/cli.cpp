#include "check.h"
#include "vault.h"

#include <cstdlib>
#include <filesystem>
#include <glib.h>
#include <string>
#include <vector>

namespace fs = std::filesystem;

struct Result {
  int status;
  std::string out;
  std::string err;
};

int main(int argc, char* argv[]) {
  if (argc != 2) {
    return EXIT_FAILURE;
  }
  gchar* dir = g_dir_make_tmp("carnet-cli-XXXXXX", nullptr);
  const fs::path scratch(dir);
  g_free(dir);
  const auto root = scratch / "vault";
  fs::create_directories(root);
  g_setenv("XDG_STATE_HOME", (scratch / "state").string().c_str(), TRUE);
  carnet::Vault vault(root);
  vault.write("Other/Target.md", "a target\n");
  vault.write("Other/Source.md", "see [[Target|alias]] and ![[image.png]]\n#work and #working\n"
                                  "broken [[Gone]] and ![[absent.jpg]]\n[[#Local]]\n");
  vault.write("image.png", "image");
  vault.write(".obsidian/ignored.md", "[[Gone]]");

  const auto run = [&](std::vector<std::string> args) {
    std::vector<gchar*> command{argv[1]};
    for (auto& arg : args) {
      command.push_back(arg.data());
    }
    command.push_back(nullptr);
    gchar* out = nullptr;
    gchar* err = nullptr;
    gint status = 0;
    GError* error = nullptr;
    const bool spawned = g_spawn_sync(nullptr, command.data(), nullptr, G_SPAWN_DEFAULT,
                                      nullptr, nullptr, &out, &err, &status, &error);
    check(spawned, "CLI process starts");
    if (error) {
      g_error_free(error);
    }
    Result result{spawned ? g_spawn_check_wait_status(status, nullptr) ? 0 : 1 : 1,
                  out ? out : "", err ? err : ""};
    g_free(out);
    g_free(err);
    return result;
  };
  const auto path = root.string();
  auto result = run({"capture", "--vault", path, "--note", "Target", "first item"});
  check(result.status == 0 && result.out == "Other/Target.md\n", "capture resolves existing note");
  check(vault.read("Other/Target.md").find("first item\n") != std::string::npos, "capture appends");
  result = run({"capture", "--vault", path, "quick item"});
  check(result.status == 0 && vault.exists("Quick Notes.md"), "capture creates quick note");
  result = run({"capture", "--vault", path, "--note", "../escape", "bad"});
  check(result.status != 0 && !fs::exists(scratch / "escape.md"), "capture cannot escape vault");
  // Windows lets only administrators and developers make symlinks.
  std::error_code linkError;
  fs::create_symlink(scratch / "outside.md", root / "shortcut.md", linkError);
  if (!linkError) {
    result = run({"capture", "--vault", path, "--note", "shortcut", "bad"});
    check(result.status != 0 && !fs::exists(scratch / "outside.md"), "capture refuses symlinks");
    fs::remove(root / "shortcut.md");
  }
#ifndef _WIN32
  check(!linkError, "symlink made");
#endif

  result = run({"search", "--vault", path, "#work"});
  check(result.status == 0 && result.out == "Other/Source.md:2: #work and #working\n", "tag search line");
  result = run({"search", "--vault", path, "#workin"});
  check(result.status == 0 && result.out.empty(), "tag boundary");
  result = run({"search", "--vault", path, "first item"});
  check(result.status == 0 && result.out.find("Other/Target.md:2:") != std::string::npos, "text search line");
  result = run({"backlinks", "--vault", path, "Target"});
  check(result.status == 0 && result.out == "Other/Source.md\n", "backlinks");
  result = run({"check-links", "--vault", path});
  check(result.status != 0 && result.out.find("Other/Source.md:3: missing [[Gone]]") != std::string::npos
            && result.out.find("missing ![[absent.jpg]]") != std::string::npos
            && result.out.find("image.png") == std::string::npos, "broken links and embeds");
  vault.write("Other/Source.md", "see [[Target]] and ![[image.png]]\n");
  result = run({"check-links", "--vault", path});
  check(result.status == 0 && result.out.empty(), "clean vault check");

  result = run({"capture", "without a default"});
  check(result.status != 0 && result.err.find("specify --vault") != std::string::npos, "no default vault");
  fs::create_directories(scratch / "state/carnet");
  const auto settings = scratch / "state/carnet/settings.json";
  g_file_set_contents(settings.string().c_str(), (std::string("{\"vaults\":[\"") + root.generic_string() + "\"]}").c_str(), -1, nullptr);
  result = run({"search", "first item"});
  check(result.status == 0 && result.out.find("Other/Target.md:2:") != std::string::npos, "last vault setting");
  fs::remove_all(scratch);
  return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}

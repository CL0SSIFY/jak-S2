#include "mod_overlay.h"

#include <algorithm>
#include <cctype>
#include <system_error>
#include <unordered_map>
#include <unordered_set>

// Mod / texture-pack file overlay (AI-assisted). See mod_overlay.h.

namespace mod_overlay {
namespace {

// The SD card (FAT/exFAT) and Windows are case-insensitive and mod files are not always cased
// like the game's ("game.cgo" vs "GAME.CGO"), so keys are lower case with '/' separators.
std::string key_of(std::string rel) {
  for (auto& c : rel) {
    c = c == '\\' ? '/' : (char)std::tolower((unsigned char)c);
  }
  while (!rel.empty() && rel.back() == '/') {
    rel.pop_back();
  }
  return rel;
}

std::string norm(const fs::path& p) {
  std::string s = p.generic_string();
  while (s.size() > 1 && s.back() == '/') {
    s.pop_back();
  }
  return s;
}

struct State {
  std::string data_root;                               // norm(data_root)
  std::unordered_map<std::string, std::string> files;  // key_of(rel) -> overlay path
  std::unordered_map<std::string, std::vector<std::string>> dirs;  // key_of(rel dir) -> names
} g;

}  // namespace

size_t set_roots(const fs::path& data_root, const std::vector<fs::path>& roots) {
  clear();
  g.data_root = norm(data_root);
  std::unordered_map<std::string, std::unordered_set<std::string>> seen_names;
  for (const auto& root : roots) {
    std::error_code ec;
    const fs::path out = root / "out";
    if (!fs::is_directory(out, ec)) {
      continue;
    }
    const std::string root_s = norm(root);
    for (auto it = fs::recursive_directory_iterator(out, ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
      if (!it->is_regular_file(ec)) {
        continue;
      }
      const std::string full = norm(it->path());
      const std::string rel = full.substr(root_s.size() + 1);  // "out/<game>/..."
      // Higher-priority roots come first: the first root to provide a file keeps it.
      g.files.emplace(key_of(rel), full);
      const auto slash = rel.find_last_of('/');
      const std::string dir_key = key_of(rel.substr(0, slash));
      const std::string name = rel.substr(slash + 1);
      if (seen_names[dir_key].insert(key_of(name)).second) {
        g.dirs[dir_key].push_back(name);
      }
    }
  }
  return g.files.size();
}

void clear() {
  g = State{};
}

bool active() {
  return !g.files.empty();
}

std::string resolve(const std::string& path) {
  if (g.files.empty()) {
    return path;
  }
  const std::string p = norm(fs::path(path));
  if (p.size() <= g.data_root.size() + 1 || p.compare(0, g.data_root.size(), g.data_root) != 0 ||
      p[g.data_root.size()] != '/') {
    return path;
  }
  const auto it = g.files.find(key_of(p.substr(g.data_root.size() + 1)));
  return it == g.files.end() ? path : it->second;
}

fs::path resolve(const fs::path& path) {
  if (g.files.empty()) {
    return path;
  }
  return fs::path(resolve(path.string()));
}

bool same_name(const std::string& a, const std::string& b) {
  return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
           return std::tolower((unsigned char)x) == std::tolower((unsigned char)y);
         });
}

std::vector<std::string> files_in(const std::string& rel_dir) {
  const auto it = g.dirs.find(key_of(rel_dir));
  return it == g.dirs.end() ? std::vector<std::string>{} : it->second;
}

}  // namespace mod_overlay

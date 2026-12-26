#include "game_select.h"

#if defined(__SWITCH__) && defined(SWITCH_GAME_MULTI)
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <string>
#include <sys/stat.h>
#include <vector>

#include "common/util/switch_game.h"

#include "game/switch/launcher_ui.h"

#include <switch.h>

// Multi-game launcher (AI-assisted). Shows launcher_ui's cover-art picker on a plain libnx
// framebuffer, waits for the player to choose (no timeout, no auto-start), then releases the
// window so the renderer can create its swapchain on it.

namespace {

const char* const kIds[launcher::kNumGames] = {"jak1", "jak2", "jak3", "jakx"};
// Jak X (AI-assisted) is a separate app with its own engine version (OpenGOAL 0.4.0 level data
// does not load in this one, and the other way round), so the launcher starts its NRO.
constexpr int kJakX = 3;
constexpr const char* kJakXNro = "sdmc:/switch/jakx/gk.nro";
constexpr const char* kLauncherDir = "sdmc:/switch/opengoal";
constexpr const char* kLastGamePath = "sdmc:/switch/opengoal/last_game.txt";
constexpr const char* kCoversDir = "sdmc:/switch/opengoal/covers";

bool is_installed(const char* id) {
  char path[64];
  std::snprintf(path, sizeof(path), "sdmc:/switch/%s/data/out/%s/obj", id, id);
  struct stat st;
  if (stat(path, &st) != 0 || !S_ISDIR(st.st_mode)) {
    return false;
  }
  return std::strcmp(id, kIds[kJakX]) != 0 || (envHasNextLoad() && stat(kJakXNro, &st) == 0);
}

int read_last_game() {
  char buf[16] = {};
  if (FILE* f = std::fopen(kLastGamePath, "r")) {
    if (std::fgets(buf, sizeof(buf), f)) {
      buf[std::strcspn(buf, "\r\n ")] = 0;
    }
    std::fclose(f);
  }
  for (int i = 0; i < launcher::kNumGames; i++) {
    if (std::strcmp(buf, kIds[i]) == 0) {
      return i;
    }
  }
  return -1;
}

void write_last_game(int i) {
  mkdir(kLauncherDir, 0777);
  if (FILE* f = std::fopen(kLastGamePath, "w")) {
    std::fputs(kIds[i], f);
    std::fclose(f);
  }
}

// ---- mods (AI-assisted) ---------------------------------------------------------------------
// sdmc:/switch/<game>/mods/<id>/ and .../texpacks/<id>/ hold only changed files, laid out like
// data/ (see common/util/mod_overlay.h), plus info.txt (name=, version=, author=,
// description=; written by the PC SD tool). The choice per game is kept in
// sdmc:/switch/opengoal/mods_<game>.txt:  "mod=<id>" and "pack=<id> on|off" lines, packs in
// priority order (top wins).

struct Entry {
  std::string id;  // folder name
  launcher::MenuItem item;
};

struct GameMods {
  std::vector<Entry> mods;   // [0] = vanilla (id "")
  std::vector<Entry> packs;  // priority order
};

GameMods g_mods[launcher::kNumGames];

std::string trim(std::string s) {
  const auto b = s.find_first_not_of(" \t\r\n");
  const auto e = s.find_last_not_of(" \t\r\n");
  return b == std::string::npos ? "" : s.substr(b, e - b + 1);
}

std::vector<std::string> list_dirs(const std::string& path) {
  std::vector<std::string> out;
  if (DIR* d = opendir(path.c_str())) {
    while (dirent* e = readdir(d)) {
      const std::string n = e->d_name;
      if (n.empty() || n[0] == '.') {
        continue;
      }
      struct stat st;
      if (stat((path + "/" + n).c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
        out.push_back(n);
      }
    }
    closedir(d);
  }
  std::sort(out.begin(), out.end());
  return out;
}

Entry read_entry(const std::string& dir, const std::string& id) {
  Entry e;
  e.id = id;
  e.item.name = id;
  std::string version, author;
  if (FILE* f = std::fopen((dir + "/" + id + "/info.txt").c_str(), "r")) {
    char line[1024];
    while (std::fgets(line, sizeof(line), f)) {
      const std::string l = line;
      const auto eq = l.find('=');
      if (eq == std::string::npos) {
        continue;
      }
      const std::string k = trim(l.substr(0, eq)), v = trim(l.substr(eq + 1));
      if (k == "name" && !v.empty()) {
        e.item.name = v;
      } else if (k == "version") {
        version = v;
      } else if (k == "author") {
        author = v;
      } else if (k == "description") {
        e.item.desc = v;
      }
    }
    std::fclose(f);
  }
  if (!version.empty()) {
    e.item.detail = (version[0] >= '0' && version[0] <= '9' ? "v" : "") + version;
  }
  if (!author.empty()) {
    e.item.detail += (e.item.detail.empty() ? "" : "  \xC2\xB7  ") + std::string("by ") + author;
  }
  return e;
}

std::string selection_path(int game) {
  return std::string(kLauncherDir) + "/mods_" + kIds[game] + ".txt";
}

void load_mods(int game) {
  GameMods& gm = g_mods[game];
  gm = GameMods{};
  const std::string base = std::string("sdmc:/switch/") + kIds[game];
  Entry vanilla;
  vanilla.item.name = "Vanilla";
  vanilla.item.desc = "Play the game as it shipped, with your normal saves.";
  gm.mods.push_back(vanilla);
  for (const auto& id : list_dirs(base + "/mods")) {
    gm.mods.push_back(read_entry(base + "/mods", id));
  }
  std::vector<Entry> found;
  for (const auto& id : list_dirs(base + "/texpacks")) {
    found.push_back(read_entry(base + "/texpacks", id));
  }

  // Saved choice: active mod + pack order / on-off. Unknown ids (deleted folders) are dropped.
  std::string mod;
  if (FILE* f = std::fopen(selection_path(game).c_str(), "r")) {
    char line[512];
    while (std::fgets(line, sizeof(line), f)) {
      const std::string l = trim(line);
      if (l.rfind("mod=", 0) == 0) {
        mod = trim(l.substr(4));
      } else if (l.rfind("pack=", 0) == 0) {
        std::string rest = trim(l.substr(5));
        bool on = true;
        const auto sp = rest.find_last_of(' ');
        if (sp != std::string::npos) {
          const std::string flag = rest.substr(sp + 1);
          if (flag == "on" || flag == "off") {
            on = flag == "on";
            rest = trim(rest.substr(0, sp));
          }
        }
        for (auto it = found.begin(); it != found.end(); ++it) {
          if (it->id == rest) {
            it->item.on = on;
            gm.packs.push_back(*it);
            found.erase(it);
            break;
          }
        }
      }
    }
    std::fclose(f);
  }
  for (auto& e : found) {  // new packs: at the bottom, off
    gm.packs.push_back(e);
  }
  bool any = false;
  for (auto& e : gm.mods) {
    e.item.on = !mod.empty() && e.id == mod;
    any |= e.item.on;
  }
  gm.mods[0].item.on = !any;
}

void save_mods(int game) {
  mkdir(kLauncherDir, 0777);
  const GameMods& gm = g_mods[game];
  if (FILE* f = std::fopen(selection_path(game).c_str(), "w")) {
    for (const auto& e : gm.mods) {
      if (e.item.on && !e.id.empty()) {
        std::fprintf(f, "mod=%s\n", e.id.c_str());
      }
    }
    for (const auto& e : gm.packs) {
      std::fprintf(f, "pack=%s %s\n", e.id.c_str(), e.item.on ? "on" : "off");
    }
    std::fclose(f);
  }
}

std::string status_of(int game) {
  const GameMods& gm = g_mods[game];
  std::string s;
  for (const auto& e : gm.mods) {
    if (e.item.on && !e.id.empty()) {
      s = "Mod: " + e.item.name;
    }
  }
  int packs = 0;
  for (const auto& e : gm.packs) {
    packs += e.item.on;
  }
  if (packs > 0) {
    const std::string p = std::to_string(packs) + (packs == 1 ? " texture pack" : " texture packs");
    s = s.empty() ? p + " on" : s + "  \xC2\xB7  " + p;
  }
  return s;
}

void fill_menu(launcher::State& s, int game, int cursor) {
  s.menu.mods.clear();
  s.menu.packs.clear();
  for (const auto& e : g_mods[game].mods) {
    s.menu.mods.push_back(e.item);
  }
  for (const auto& e : g_mods[game].packs) {
    s.menu.packs.push_back(e.item);
  }
  const int n = (int)s.menu.mods.size() + (int)s.menu.packs.size();
  s.menu.cursor = std::clamp(cursor, 0, std::max(n - 1, 0));
}

// One button press in the open mods menu. Returns true when something changed.
bool menu_input(launcher::State& s, int game, u64 down) {
  GameMods& gm = g_mods[game];
  const int nmods = (int)gm.mods.size(), n = nmods + (int)gm.packs.size();
  int c = s.menu.cursor;
  bool changed = false;
  if (down & HidNpadButton_AnyUp) {
    c = (c + n - 1) % n;
  }
  if (down & HidNpadButton_AnyDown) {
    c = (c + 1) % n;
  }
  if (down & HidNpadButton_A) {
    if (c < nmods) {
      for (int i = 0; i < nmods; i++) {
        gm.mods[i].item.on = i == c;
      }
    } else {
      auto& on = gm.packs[c - nmods].item.on;
      on = !on;
    }
    changed = true;
  }
  if (c >= nmods && (down & (HidNpadButton_L | HidNpadButton_ZL)) && c > nmods) {
    std::swap(gm.packs[c - nmods], gm.packs[c - nmods - 1]);
    c--;
    changed = true;
  }
  if (c >= nmods && (down & (HidNpadButton_R | HidNpadButton_ZR)) && c < n - 1) {
    std::swap(gm.packs[c - nmods], gm.packs[c - nmods + 1]);
    c++;
    changed = true;
  }
  const bool moved = c != s.menu.cursor;
  if (changed) {
    save_mods(game);
    s.status[game] = status_of(game);
  }
  fill_menu(s, game, c);
  return changed || moved;
}

// Next installed game from `from` in direction `dir` (wraps); `from` if none other.
int step(const launcher::State& s, int from, int dir) {
  for (int k = 1; k <= launcher::kNumGames; k++) {
    const int i = (from + dir * k + launcher::kNumGames * 2) % launcher::kNumGames;
    if (s.installed[i]) {
      return i;
    }
  }
  return from;
}

// Small diagnostic log next to the launcher (the game's own logs aren't set up yet).
FILE* g_log = nullptr;
void lg(const char* fmt, ...) {
  if (!g_log) {
    mkdir(kLauncherDir, 0777);
    g_log = std::fopen("sdmc:/switch/opengoal/launcher_log.txt", "w");
    if (!g_log) {
      return;
    }
  }
  std::fprintf(g_log, "[%8llu ms] ", (unsigned long long)(armTicksToNs(armGetSystemTick()) / 1000000));
  va_list ap;
  va_start(ap, fmt);
  std::vfprintf(g_log, fmt, ap);
  va_end(ap);
  std::fputc('\n', g_log);
  std::fflush(g_log);
}

// The screen is composed into this cache only when something changes; every loop iteration
// copies it to the display. Presenting continuously (instead of only on change) matters on
// Switch 2: a frame queued before the display layer is up would otherwise be the only one.
std::vector<uint32_t> g_frame;
int g_presents = 0;

void present(Framebuffer& fb) {
  u32 stride = 0;
  auto* px = (uint32_t*)framebufferBegin(&fb, &stride);
  if (px && stride >= (u32)launcher::kScreenW * 4) {
    for (int y = 0; y < launcher::kScreenH; y++) {
      std::memcpy((uint8_t*)px + (size_t)y * stride, &g_frame[(size_t)y * launcher::kScreenW],
                  launcher::kScreenW * 4);
    }
  }
  if (g_presents < 3) {
    lg("present #%d: px=%p stride=%u", g_presents, (void*)px, (unsigned)stride);
  }
  g_presents++;
  framebufferEnd(&fb);  // always paired with Begin (framebuffer.h)
}

}  // namespace

void switch_run_game_picker() {
  launcher::State s;
  int first = -1;
  for (int i = 0; i < launcher::kNumGames; i++) {
    s.installed[i] = is_installed(kIds[i]);
    if (s.installed[i] && first < 0) {
      first = i;
    }
  }
  for (int i = 0; i < launcher::kNumGames; i++) {
    if (s.installed[i] && i != kJakX) {
      load_mods(i);
      s.status[i] = status_of(i);
    }
  }
  const int last = read_last_game();
  s.selected = (last >= 0 && s.installed[last]) ? last : (first >= 0 ? first : 0);
  lg("launcher start; installed jak1=%d jak2=%d jak3=%d jakx=%d, selected=%d",
     s.installed[0], s.installed[1], s.installed[2], s.installed[3], s.selected);
  Framebuffer fb;
  Result rc = framebufferCreate(&fb, nwindowGetDefault(), launcher::kScreenW, launcher::kScreenH,
                                PIXEL_FORMAT_RGBA_8888, 2);
  lg("framebufferCreate rc=0x%x", rc);
  if (R_FAILED(rc)) {
    std::exit(0);  // no display for the menu: back to hbmenu rather than guess a game
  }
  rc = framebufferMakeLinear(&fb);
  lg("framebufferMakeLinear rc=0x%x", rc);
  if (R_FAILED(rc)) {
    framebufferClose(&fb);
    std::exit(0);
  }
  const bool ui_ok = launcher::init(kCoversDir);
  lg("launcher::init ok=%d", ui_ok);
  g_frame.resize((size_t)launcher::kScreenW * launcher::kScreenH);

  padConfigureInput(1, HidNpadStyleSet_NpadStandard);
  PadState pad;
  padInitializeDefault(&pad);

  int chosen = -1;
  bool dirty = true;
  while (appletMainLoop()) {
    padUpdate(&pad);
    const u64 down = padGetButtonsDown(&pad);
    if (s.menu.open) {  // AI-assisted: the selected game's mods menu
      if (down & (HidNpadButton_B | HidNpadButton_Plus)) {
        s.menu.open = false;
        dirty = true;
      } else if (down) {
        dirty |= menu_input(s, s.selected, down);
      }
      if (dirty) {
        launcher::draw(g_frame.data(), launcher::kScreenW, s);
        dirty = false;
      }
      present(fb);
      continue;
    }
    if ((down & HidNpadButton_X) && s.installed[s.selected] && s.selected != kJakX) {
      load_mods(s.selected);  // re-read: cheap, and picks up folders added since boot
      s.status[s.selected] = status_of(s.selected);
      fill_menu(s, s.selected, 0);
      s.menu.open = true;
      launcher::draw(g_frame.data(), launcher::kScreenW, s);
      present(fb);
      continue;
    }
    if (down & (HidNpadButton_AnyLeft | HidNpadButton_AnyUp | HidNpadButton_L)) {
      const int n = step(s, s.selected, -1);
      dirty |= n != s.selected;
      s.selected = n;
    }
    if (down & (HidNpadButton_AnyRight | HidNpadButton_AnyDown | HidNpadButton_R)) {
      const int n = step(s, s.selected, +1);
      dirty |= n != s.selected;
      s.selected = n;
    }
    if ((down & HidNpadButton_A) && s.installed[s.selected]) {
      chosen = s.selected;
      break;
    }
    if (down & (HidNpadButton_Plus | HidNpadButton_B)) {
      break;
    }
    if (dirty) {
      launcher::draw(g_frame.data(), launcher::kScreenW, s);
      dirty = false;
    }
    present(fb);  // waits for the display, so the loop runs at the display rate
  }
  lg("menu left: chosen=%d after %d presents", chosen, g_presents);

  if (chosen >= 0) {
    s.loading = true;
    launcher::draw(g_frame.data(), launcher::kScreenW, s);
    present(fb);
    present(fb);
    write_last_game(chosen);
  }
  if (chosen == kJakX) {
    const Result nl = envSetNextLoad(kJakXNro, kJakXNro);
    lg("next load -> %s rc=0x%x", kJakXNro, (unsigned)nl);
    chosen = -1;  // leave this app; the loader starts Jak X next
  }
  if (g_log) {
    std::fclose(g_log);
    g_log = nullptr;
  }
  // Give the default window back before the renderer creates its swapchain on it.
  framebufferClose(&fb);
  launcher::shutdown();
  if (chosen < 0) {
    std::exit(0);  // + / B: back to hbmenu
  }
  switch_set_game_name(kIds[chosen]);
  // Mods (AI-assisted): hand the choice to main() (applied after the data folder is set up).
  std::string mod;
  std::vector<std::string> packs;
  for (const auto& e : g_mods[chosen].mods) {
    if (e.item.on && !e.id.empty()) {
      mod = e.id;
    }
  }
  for (const auto& e : g_mods[chosen].packs) {
    if (e.item.on) {
      packs.push_back(e.id);
    }
  }
  switch_set_mod_selection(mod, packs);
  for (auto& gm : g_mods) {
    gm = GameMods{};
  }
}

#endif

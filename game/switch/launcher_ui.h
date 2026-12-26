#pragma once

/*!
 * Multi-game launcher screen (AI-assisted). Pure C++ (no libnx) so it can also be built on a
 * PC to render preview screenshots (scripts/switch/launcher_preview.cpp).
 *
 * Layout: selected game's title + subtitle across the top, a row of cover tiles (the
 * selected one outlined), button hints bottom right. Pixels are
 * RGBA8888 in memory order (R, G, B, A), 1920x1080.
 */
#include <cstdint>
#include <string>
#include <vector>

namespace launcher {

constexpr int kScreenW = 1920;
constexpr int kScreenH = 1080;
constexpr int kNumGames = 4;  // jak1, jak2, jak3, jakx

// Mods menu (AI-assisted): one per game, opened with X. One mod at a time (row 0 = the
// unmodded game); texture packs stack, listed highest priority first.
struct MenuItem {
  std::string name;
  std::string detail;  // "v1.2 · by someone", may be empty
  std::string desc;    // one-paragraph description, may be empty
  bool on = false;     // mod: the active one; pack: switched on
};

struct ModMenu {
  bool open = false;
  std::vector<MenuItem> mods;   // [0] = "Vanilla"
  std::vector<MenuItem> packs;  // priority order, top wins
  int cursor = 0;               // 0..mods.size()-1, then the packs
};

struct State {
  int selected = 0;                  // index into the games
  bool installed[kNumGames] = {};    // not-installed games are shown dimmed
  bool loading = false;              // "Starting ..." overlay
  std::string status[kNumGames];     // e.g. "Mod: Randomizer · 2 texture packs"; "" = vanilla
  ModMenu menu;                      // for `selected`
};

// Decodes the built-in images and loads <covers_dir>/<game>.{jpg,jpeg,png} when present.
// covers_dir may be null. Returns false only if the built-in images fail to decode.
bool init(const char* covers_dir);
void draw(uint32_t* px, int stride_px, const State& s);
void shutdown();

}  // namespace launcher

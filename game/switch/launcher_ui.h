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

namespace launcher {

constexpr int kScreenW = 1920;
constexpr int kScreenH = 1080;
constexpr int kNumGames = 3;  // jak1, jak2, jak3

struct State {
  int selected = 0;                  // index into the games
  bool installed[kNumGames] = {};    // not-installed games are shown dimmed
  bool loading = false;              // "Starting ..." overlay
};

// Decodes the built-in images and loads <covers_dir>/<game>.{jpg,jpeg,png} when present.
// covers_dir may be null. Returns false only if the built-in images fail to decode.
bool init(const char* covers_dir);
void draw(uint32_t* px, int stride_px, const State& s);
void shutdown();

}  // namespace launcher

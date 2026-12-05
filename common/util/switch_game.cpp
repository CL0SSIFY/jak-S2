#include "switch_game.h"

#ifdef SWITCH_HAS_GAME_DIR
#include <cstring>

namespace {
#ifdef SWITCH_GAME_NAME
const char* g_switch_game = SWITCH_GAME_NAME;
// scripts/package-switch.sh identifies a single-game NRO by this literal; the paths
// themselves are built at runtime now, so switch_game_dir() derives from it (which also stops
// the linker from discarding it).
const char kSwitchGameMarker[] = "sdmc:/switch/" SWITCH_GAME_NAME "/gk.nro";
#else
// Multi-game NRO: overwritten by the launcher before main(). Until then (or if the player
// exits the menu) anything logged goes to the launcher's own folder, not to a game's.
const char* g_switch_game = "opengoal";
#endif
}  // namespace

const char* switch_game_name() {
  return g_switch_game;
}

std::string switch_game_dir() {
#ifdef SWITCH_GAME_NAME
  return std::string(kSwitchGameMarker, sizeof(kSwitchGameMarker) - 1 - sizeof("/gk.nro") + 1);
#else
  return std::string("sdmc:/switch/") + g_switch_game;
#endif
}

namespace {
std::string& mod_storage() {
  static std::string s;
  return s;
}
std::vector<std::string>& texpack_storage() {
  static std::vector<std::string> v;
  return v;
}
}  // namespace

void switch_set_mod_selection(const std::string& mod, const std::vector<std::string>& texpacks) {
  mod_storage() = mod;
  texpack_storage() = texpacks;
}

const std::string& switch_selected_mod() {
  return mod_storage();
}

const std::vector<std::string>& switch_selected_texpacks() {
  return texpack_storage();
}

void switch_set_game_name(const char* name) {
  for (const char* g : {"jak1", "jak2", "jak3"}) {
    if (std::strcmp(name, g) == 0) {
      g_switch_game = g;  // point at the literal, never at caller storage
      return;
    }
  }
}
#endif

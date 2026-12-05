#pragma once

/*!
 * Which game this Switch process runs, i.e. which sdmc:/switch/<game>/ install it uses for
 * data/, saves and logs.
 *
 * Single-game NROs (-DSWITCH_GAME=jak1/jak2/jak3) bake the answer in (SWITCH_GAME_NAME).
 * The multi-game NRO (-DSWITCH_GAME=all -> SWITCH_GAME_MULTI) asks at startup: the launcher
 * (game/switch/game_select.cpp) runs from a priority-101 constructor, before anything opens a
 * log, and calls switch_set_game_name(). Everything downstream then resolves exactly as in a
 * single-game build. (AI-assisted)
 */
#if defined(__SWITCH__) && (defined(SWITCH_GAME_NAME) || defined(SWITCH_GAME_MULTI))
#define SWITCH_HAS_GAME_DIR 1
#include <string>
#include <vector>

// "jak1", "jak2" or "jak3". Never null. Multi-game NRO before a game is chosen: "opengoal"
// (the launcher's own folder, sdmc:/switch/opengoal).
const char* switch_game_name();
// "sdmc:/switch/<game>"
std::string switch_game_dir();
// Multi-game NRO only: called once by the launcher before main().
void switch_set_game_name(const char* name);

// Mods (AI-assisted). The launcher's choice for the chosen game: `mod` = folder name under
// <game dir>/mods/ ("" = vanilla); `texpacks` = folder names under <game dir>/texpacks/ that
// are switched on, highest priority first. Function-local statics: safe to set from the
// launcher's priority-101 constructor.
void switch_set_mod_selection(const std::string& mod, const std::vector<std::string>& texpacks);
const std::string& switch_selected_mod();
const std::vector<std::string>& switch_selected_texpacks();
#endif

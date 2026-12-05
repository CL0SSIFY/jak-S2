#include "game/switch/game_select.h"

#if defined(__SWITCH__) && defined(SWITCH_GAME_MULTI)
// Mods (AI-assisted): applies the launcher's mod / texture-pack choice. Kept apart from
// game_select.cpp because that file includes <switch.h>, whose u128 clashes with
// common_types.h (pulled in by FileUtil.h / run_log.h).
#include <string>
#include <vector>

#include "common/util/FileUtil.h"
#include "common/util/mod_overlay.h"
#include "common/util/switch_game.h"

#include "game/switch/run_log.h"

void switch_apply_mod_selection() {
  const std::string& mod = switch_selected_mod();
  const auto& packs = switch_selected_texpacks();
  if (mod.empty() && packs.empty()) {
    switch_run_logf("[mods] none (original game)");
    return;
  }
  const std::string game_dir = switch_game_dir();
  std::vector<fs::path> roots;
  if (!mod.empty()) {
    roots.push_back(fs::path(game_dir) / "mods" / mod);
  }
  for (const auto& p : packs) {
    roots.push_back(fs::path(game_dir) / "texpacks" / p);
  }
  const size_t files = mod_overlay::set_roots(file_util::get_jak_project_dir(), roots);
  switch_run_logf("[mods] mod='%s' texture packs=%d, %u overlay files", mod.c_str(),
                  (int)packs.size(), (unsigned)files);
  for (const auto& r : roots) {
    switch_run_logf("[mods]   root %s", r.string().c_str());
  }
  if (!mod.empty()) {
    // Separate saves + settings per mod: <game dir>/mods/<mod>/OpenGOAL/<game>/{saves,settings}.
    const fs::path cfg = fs::path(game_dir) / "mods" / mod;
    file_util::override_user_config_dir(cfg, true);
    switch_run_logf("[mods] saves and settings in %s/OpenGOAL", cfg.string().c_str());
  }
}
#endif

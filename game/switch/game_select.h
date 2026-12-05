#pragma once

#if defined(__SWITCH__) && defined(SWITCH_GAME_MULTI)
// Multi-game NRO launcher: cover-art picker (launcher_ui) for the games installed under
// sdmc:/switch/<game>/data/; waits for A (no timeout), then sets switch_game_name(). + or B
// exits back to hbmenu. Must run before anything opens a log or initializes graphics.
// (AI-assisted)
void switch_run_game_picker();

// Mods (AI-assisted): applies the launcher's choice for the chosen game -- file overlay roots
// (mod first, then the switched-on texture packs, top first) and, for a mod, its own save and
// settings folder (<game dir>/mods/<mod>/OpenGOAL/). Call from main() right after
// file_util::setup_project_path(), before any game thread exists.
void switch_apply_mod_selection();
#endif

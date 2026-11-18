#pragma once

#if defined(__SWITCH__) && defined(SWITCH_GAME_MULTI)
// Multi-game NRO launcher: cover-art picker (launcher_ui) for the games installed under
// sdmc:/switch/<game>/data/; waits for A (no timeout), then sets switch_game_name(). + or B
// exits back to hbmenu. Must run before anything opens a log or initializes graphics.
// (AI-assisted)
void switch_run_game_picker();
#endif

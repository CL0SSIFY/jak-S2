#include "game_select.h"

#if defined(__SWITCH__) && defined(SWITCH_GAME_MULTI)
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>
#include <vector>

#include "common/util/switch_game.h"

#include "game/switch/launcher_ui.h"

#include <switch.h>

// Multi-game launcher (AI-assisted). Shows launcher_ui's cover-art picker on a plain libnx
// framebuffer, waits for the player to choose (no timeout, no auto-start), then releases the
// window so the renderer can create its swapchain on it.

namespace {

const char* const kIds[launcher::kNumGames] = {"jak1", "jak2", "jak3"};
constexpr const char* kLauncherDir = "sdmc:/switch/opengoal";
constexpr const char* kLastGamePath = "sdmc:/switch/opengoal/last_game.txt";
constexpr const char* kCoversDir = "sdmc:/switch/opengoal/covers";

bool is_installed(const char* id) {
  char path[64];
  std::snprintf(path, sizeof(path), "sdmc:/switch/%s/data/out/%s/obj", id, id);
  struct stat st;
  return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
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
  const int last = read_last_game();
  s.selected = (last >= 0 && s.installed[last]) ? last : (first >= 0 ? first : 0);
  lg("launcher start; installed jak1=%d jak2=%d jak3=%d, selected=%d", s.installed[0],
     s.installed[1], s.installed[2], s.selected);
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
}
#endif

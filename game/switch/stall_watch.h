#pragma once
/*!
 * Freeze logging (AI-assisted): which step the render thread and the game (EE) thread are in, and
 * for how long. The SD-log writer thread checks it four times a second and logs a step that does
 * not end, a pause of the whole program, and a slow SD card. No thread of its own.
 */
#if defined(__SWITCH__)

#include <atomic>
#include <cstdio>

#include "common/util/FsLock.h"

struct SwitchStage {
  std::atomic<const char*> name{nullptr};  // string literals only
  std::atomic<long long> since_ms{0};
  void enter(const char* n) {
    since_ms.store(switch_fs_now_ms(), std::memory_order_relaxed);
    name.store(n, std::memory_order_release);
  }
};
inline SwitchStage g_switch_render_stage;
inline SwitchStage g_switch_ee_stage;
//! Time the EE spent waiting for the render thread since the last report, in microseconds.
inline std::atomic<long long> g_switch_ee_wait_us{0};

void switch_stall_log(const char* line);  // dk_renderer.cpp

//! One call per wake-up of the log writer thread. asked_ms = how long it meant to sleep.
inline void switch_stall_check(long long slept_ms, long long asked_ms) {
  char line[320];
  const long long now = switch_fs_now_ms();
  if (slept_ms > asked_ms + 400) {
    snprintf(line, sizeof(line),
             "[stall] whole program paused %lld ms (system, HOME menu or overlay)",
             slept_ms - asked_ms);
    switch_stall_log(line);
  }
  static long long s_reported_since[2] = {-1, -1};
  SwitchStage* st[2] = {&g_switch_render_stage, &g_switch_ee_stage};
  const char* who[2] = {"render", "game"};
  for (int i = 0; i < 2; i++) {
    const char* name = st[i]->name.load(std::memory_order_acquire);
    const long long since = st[i]->since_ms.load(std::memory_order_relaxed);
    if (!name || now - since < 700 || s_reported_since[i] == since) {
      continue;
    }
    s_reported_since[i] = since;  // once per stuck step
    const char* other = st[1 - i]->name.load(std::memory_order_acquire);
    const long long held = switch_fs_owner_since_ms().load(std::memory_order_relaxed);
    snprintf(line, sizeof(line),
             "[stall] %s thread in '%s' for %lld ms | %s thread in '%s' for %lld ms | SD card "
             "used by %s for %lld ms",
             who[i], name, now - since, who[1 - i], other ? other : "-",
             other ? now - st[1 - i]->since_ms.load(std::memory_order_relaxed) : 0LL,
             switch_fs_owner_label().load(std::memory_order_relaxed), held ? now - held : 0LL);
    switch_stall_log(line);
  }
  const long long waited = switch_fs_longest_wait_ms().exchange(0, std::memory_order_relaxed);
  const long long hold = switch_fs_longest_hold_ms().exchange(0, std::memory_order_relaxed);
  if (waited > 100 || hold > 250) {
    snprintf(line, sizeof(line),
             "[stall] SD card: longest wait %lld ms (%s waited for %s), longest use %lld ms (%s)",
             waited, switch_fs_longest_waiter().load(std::memory_order_relaxed),
             switch_fs_longest_wait_owner().load(std::memory_order_relaxed), hold,
             switch_fs_longest_holder().load(std::memory_order_relaxed));
    switch_stall_log(line);
  }
}

#endif

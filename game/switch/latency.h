#pragma once

/*!
 * Input latency telemetry (AI-assisted, Switch). Timestamps in system ticks:
 *   poll      the render thread pumped SDL events (controller state is fresh)
 *   ee read   the game read pad 0 (CPadGetData) -- remembers which poll it saw
 *   present   the frame built from that read was presented / the present call returned
 * DkDisplay::render() averages them into a "[lat]" run-log line per report period.
 * Header-only atomics, no locks: written by one thread each, read by the render thread.
 */
#if defined(__SWITCH__)
#include <atomic>
#include <cstdint>

namespace switch_latency {

// Same clock as armGetSystemTick() / dkdev::tick_now() (no <switch.h> here: its u128 clashes
// with common_types.h in kernel code).
inline uint64_t now_tick() {
  uint64_t t;
  asm volatile("mrs %0, cntpct_el0" : "=r"(t));
  return t;
}

inline std::atomic<uint64_t> g_last_poll{0};       // render thread: last event pump
inline std::atomic<uint64_t> g_release{0};         // render thread: game woken (frame_idx++)
inline std::atomic<uint64_t> g_ee_read{0};         // game thread: pad 0 read
inline std::atomic<uint64_t> g_ee_read_poll{0};    // the poll that read saw

// Called by CPadGetData for pad 0.
inline void on_ee_pad_read(uint64_t now) {
  g_ee_read_poll.store(g_last_poll.load(std::memory_order_relaxed), std::memory_order_relaxed);
  g_ee_read.store(now, std::memory_order_relaxed);
}

}  // namespace switch_latency
#endif

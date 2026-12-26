#pragma once

#include "common/common_types.h"

/*!
 * LAN play for Jak X (AI-assisted).
 *
 * The game's GOAL code is complete, but it talks to Sony's SCE-RT "DME" library, which only
 * existed on the PS2. This implements the part of that interface which LAN games use:
 *  - finding games: UDP broadcast on port 11101
 *  - the session:   one TCP connection between every pair of players, port 11102
 *  - in-race data:  the game's own UDP packets on port 11100 (knet-udp-socket-*)
 * Callbacks into GOAL are queued here and run by the GOAL half (net-init.gc), so that they run
 * with the proper process register.
 */
namespace jakx {
namespace lan {

void init_globals();
// knet-scert-function-N-args: *scert-function-id* selects the function
u64 scert_call(u32 id, u32 a0, u32 a1, u32 a2);
// next queued callback: args = [function, a, b, c, d]. Returns 0 when there are none.
u64 next_callback(u32 scratch, u32 args);
constexpr u32 SCRATCH_SIZE = 16 * 1024;

u64 dev9_present();
u64 start_hw();
u64 poll_is_started(s32 config);
u64 shutdown_hw();
u64 poll_is_shutdown();
u64 get_config_list();
u64 get_mac(u32 out);

u64 udp_open(s32 port);
u64 udp_close(s32 sock);
u64 udp_sendto(s32 sock, u32 data, s32 len, u32 ip, s32 port);
u64 udp_recvfrom(s32 sock, u32 data, s32 max_len, u32 ip_out, u32 port_out);

}  // namespace lan
}  // namespace jakx

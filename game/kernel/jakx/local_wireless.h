#pragma once

#include <functional>
#include <vector>

#include "common/common_types.h"

/*!
 * Console-to-console "local wireless" for Jak X LAN games, no router needed (AI-assisted).
 *
 * The host creates a wireless network with the system's ldn service and advertises its game in
 * it; the others scan, join and get an IP address. From there on knetwork_lan.cpp uses ordinary
 * sockets, exactly like on a LAN. The network belongs to the host: it ends when the host leaves.
 *
 * On PC there is no ldn. For testing, OPENGOAL_FAKE_WIRELESS=<folder> replaces the radio with
 * files in that folder.
 */
namespace jakx {
namespace wireless {

constexpr u32 MAX_ADVERT = 384;

struct Game {
  u32 ip;  // of the host, host byte order
  std::vector<u8> advert;
};

bool available();          // can this machine do it at all?
bool start();              // take over the radio
void stop();
bool active();             // between start() and stop()
bool host(int max_players);  // blocks for about a second
bool join(u32 host_ip);      // blocks for a few seconds at most
void leave();
bool connected();          // still in the network that we made or joined?
u32 ip();                  // our address in that network, 0 when there is none
// is this player's console still in the network? True when unknown.
bool has_player(u32 ip);
void advertise(const std::vector<u8>& data);
void keep_scanning();      // scan in the background for the next few seconds
std::vector<Game> games(); // seen in the last seconds

}  // namespace wireless
}  // namespace jakx

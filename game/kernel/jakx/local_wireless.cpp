#include "local_wireless.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>

#include "common/log/log.h"

#ifdef __SWITCH__
#include <cstdio>
#include <memory>
#define u128 nx_u128  // common_types.h has its own
#include <switch.h>
#undef u128
#else
#include <filesystem>
#include <fstream>
#endif

namespace jakx {
namespace wireless {
namespace {

bool g_active = false;
bool g_connected = false;
u32 g_ip = 0;
#ifdef __SWITCH__
// Which ldn service we opened. The system service's local-wireless path does NOT use the
// authentication challenge that fails console-to-console (0x28cb), so we try it first.
LdnServiceType g_service_type = LdnServiceType_User;
#endif

#ifdef __SWITCH__

constexpr s64 kScanForMs = 6000;
constexpr s64 kForgetMs = 7000;

s64 now_ms() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

constexpr u16 kSceneId = 0x4a58;  // "JX"
constexpr s16 kVersion = 1;       // consoles with another version can't join
constexpr u8 kPassphrase[16] = {'J', 'a', 'k', 'X', ' ', 'O', 'p', 'e',
                                'n', 'G', 'O', 'A', 'L', ' ', 'L', 'W'};

struct Seen {
  LdnNetworkInfo info;
  s64 when;
};

std::mutex g_ldn_mutex;   // one ldn operation at a time (a scan takes about a second)
std::mutex g_seen_mutex;  // g_seen only, never held for long
std::vector<Seen> g_seen;
Thread g_thread;
bool g_thread_running = false;
volatile bool g_thread_stop = false;
std::atomic<s64> g_scan_until{0};
LdnNetworkInfo g_scan_buf[0x18];
s64 g_last_check = 0;
LdnNetworkInfo g_network;

bool ok(const char* what, Result rc) {
  if (R_FAILED(rc)) {
    lg::error("[wireless] {} failed: 0x{:x}", what, (u32)rc);
    return false;
  }
  return true;
}

LdnState state() {
  LdnState s = LdnState_None;
  return R_SUCCEEDED(ldnGetState(&s)) ? s : LdnState_None;
}

// Every network carries the "local communication id" of the game that homebrew was started through,
// and the system may refuse any id that this game does not list. The two consoles are normally
// started through different games, so which ids both sides accept decides who can host.
std::vector<u64> g_host_ids;  // to try as a host, in this order; -1 = let the system choose

void find_host_ids() {
  g_host_ids.clear();
  // for testing: one hexadecimal id to try first
  if (FILE* f = fopen("sdmc:/switch/jakx/gk_ldn_id.txt", "r")) {
    unsigned long long id = 0;
    if (fscanf(f, "%llx", &id) == 1 && id) {
      lg::info("[wireless] id {:016x} from gk_ldn_id.txt", (u64)id);
      g_host_ids.push_back(id);
    }
    fclose(f);
  }
  u64 program = 0;
  svcGetInfo(&program, InfoType_ProgramId, CUR_PROCESS_HANDLE, 0);
  std::vector<u64> listed;
  if (ok("ns", nsInitialize())) {
    auto data = std::make_unique<NsApplicationControlData>();
    u64 size = 0;
    if (ok("read the game's ids", nsGetApplicationControlData(NsApplicationControlSource_Storage,
                                                              program, data.get(),
                                                              sizeof(*data), &size)) &&
        size >= sizeof(data->nacp)) {
      for (u64 id : data->nacp.local_communication_id) {
        if (id && std::find(listed.begin(), listed.end(), id) == listed.end()) {
          lg::info("[wireless] game {:016x} lists id {:016x}", program, id);
          listed.push_back(id);
        }
      }
    }
    nsExit();
  }
  // a Switch 2 game that lists a Switch 1 id (01...) shares it with that game on the Switch 1
  for (u64 id : listed) {
    if ((id >> 56) == 0x01) {
      g_host_ids.push_back(id);
    }
  }
  g_host_ids.push_back((u64)-1);
}

LdnIntentId intent(u64 id) {
  LdnIntentId i{};
  i.local_communication_id = (s64)id;
  i.scene_id = kSceneId;
  return i;
}

LdnSecurityConfig security() {
  LdnSecurityConfig c{};
  c.security_mode = LdnSecurityMode_Product;
  c.passphrase_size = sizeof(kPassphrase);
  memcpy(c.passphrase, kPassphrase, sizeof(kPassphrase));
  return c;
}

LdnUserConfig user() {
  LdnUserConfig c{};
  strcpy(c.user_name, "JakX");
  return c;
}

// back to "initialized", from whatever we were doing
void close_all() {
  switch (state()) {
    case LdnState_AccessPointCreated:
      ldnDestroyNetwork();
      ldnCloseAccessPoint();
      break;
    case LdnState_AccessPoint:
      ldnCloseAccessPoint();
      break;
    case LdnState_StationConnected:
      ldnDisconnect();
      ldnCloseStation();
      break;
    case LdnState_Station:
      ldnCloseStation();
      break;
    case LdnState_None:
    case LdnState_Error:
      // the system took the radio away (sleep, flight mode): start over
      ldnExit();
      ok("restart", ldnInitialize(g_service_type));
      break;
    default:
      break;
  }
}

bool read_ip() {
  LdnIpv4Address a{};
  LdnSubnetMask m{};
  if (!ok("get address", ldnGetIpv4Address(&a, &m))) {
    return false;
  }
  g_ip = a.addr;
  ldnGetNetworkInfo(&g_network);
  g_last_check = now_ms();
  return g_ip != 0;
}

void scan_once() {
  if (state() != LdnState_Station) {
    close_all();
    if (!ok("open station", ldnOpenStation())) {
      g_scan_until = 0;
      return;
    }
  }
  LdnScanFilter filter{};
  // any game's id: joining may be refused, but then the log says so
  filter.network_id.intent_id = intent(0);
  filter.flags = LdnScanFilterFlag_SceneId;
  s32 n = 0;
  if (!ok("scan", ldnScan(0, &filter, g_scan_buf, 0x18, &n))) {
    return;
  }
  const s64 now = now_ms();
  std::lock_guard<std::mutex> lock(g_seen_mutex);
  for (s32 i = 0; i < n && i < 0x18; i++) {
    const LdnNetworkInfo& info = g_scan_buf[i];
    bool known = false;
    for (auto& s : g_seen) {
      if (!memcmp(&s.info.network_id.session_id, &info.network_id.session_id,
                  sizeof(LdnSessionId))) {
        s = {info, now};
        known = true;
      }
    }
    if (!known) {
      lg::info("[wireless] found a network, {} of {} consoles, id {:016x}, channel {}, host is a {}",
               info.node_count, info.node_count_max,
               (u64)info.network_id.intent_id.local_communication_id, info.common.channel,
               info.nodes[0].platform == 1 ? "Switch 2" : "Switch 1");
      g_seen.push_back({info, now});
    }
  }
}

void scan_thread(void*) {
  while (!g_thread_stop) {
    if (now_ms() < g_scan_until) {
      std::lock_guard<std::mutex> lock(g_ldn_mutex);
      if (now_ms() < g_scan_until) {  // host() and join() cancel it
        scan_once();
      }
    }
    svcSleepThread(100'000'000);
  }
}

void check_network() {
  if (!g_connected || now_ms() - g_last_check < 500) {
    return;
  }
  g_last_check = now_ms();
  const LdnState s = state();
  if (s != LdnState_AccessPointCreated && s != LdnState_StationConnected) {
    lg::warn("[wireless] the network is gone (state {})", (int)s);
    g_connected = false;
    g_ip = 0;
    return;
  }
  ldnGetNetworkInfo(&g_network);
}

#else

std::string fake_folder() {
  const char* e = getenv("OPENGOAL_FAKE_WIRELESS");
  return e ? e : "";
}
std::string fake_file(const std::string& ip) {
  return fake_folder() + "/" + ip + ".game";
}
u32 fake_ip() {
  const char* e = getenv("OPENGOAL_LAN_ADDR");
  unsigned a, b, c, d;
  return e && sscanf(e, "%u.%u.%u.%u", &a, &b, &c, &d) == 4 ? a << 24 | b << 16 | c << 8 | d : 0;
}
std::string fake_name(u32 ip) {
  return std::to_string(ip);
}
bool g_hosting = false;
u32 g_joined = 0;

#endif

}  // namespace

bool active() {
  return g_active;
}

#ifdef __SWITCH__

bool available() {
  return true;
}

// Open ldn. Prefer ldn:s (system): per the LDN docs the authentication challenge that rejects
// a Switch 1 <-> Switch 2 join (0x28cb) is only used by the user service, so the system path may
// let the two consoles connect. If the system service is not granted to homebrew, fall back to
// the user service (today's behaviour). gk_ldn_user.txt forces the user service.
bool open_ldn() {
  bool force_user = false;
  if (FILE* fp = fopen("sdmc:/switch/jakx/gk_ldn_user.txt", "r")) {
    force_user = true;
    fclose(fp);
  }
  if (!force_user) {
    const Result rc = ldnInitialize(LdnServiceType_System);
    if (R_SUCCEEDED(rc)) {
      g_service_type = LdnServiceType_System;
      lg::info("[wireless] using the system service (ldn:s)");
      return true;
    }
    lg::warn("[wireless] system service refused (0x{:x}), using the user service", (u32)rc);
    ldnExit();  // drop any half-open state before the fallback
  }
  g_service_type = LdnServiceType_User;
  return ok("start", ldnInitialize(LdnServiceType_User));
}

bool start() {
  if (g_active) {
    return true;
  }
  if (!open_ldn()) {
    return false;
  }
  g_thread_stop = false;
  g_scan_until = 0;
  Result rc = threadCreate(&g_thread, scan_thread, nullptr, nullptr, 0x8000, 0x3b, -2);
  if (R_SUCCEEDED(rc)) {
    rc = threadStart(&g_thread);
    if (R_FAILED(rc)) {
      threadClose(&g_thread);
    }
  }
  if (!ok("scan thread", rc)) {
    ldnExit();
    return false;
  }
  g_thread_running = true;
  g_active = true;
  find_host_ids();
  lg::info("[wireless] ready");
  return true;
}

void stop() {
  if (!g_active) {
    return;
  }
  leave();
  if (g_thread_running) {
    g_thread_stop = true;
    threadWaitForExit(&g_thread);
    threadClose(&g_thread);
    g_thread_running = false;
  }
  ldnExit();
  g_active = false;
  std::lock_guard<std::mutex> lock(g_seen_mutex);
  g_seen.clear();
  lg::info("[wireless] stopped");
}

bool host(int max_players) {
  if (!g_active) {
    return false;
  }
  g_scan_until = 0;
  std::lock_guard<std::mutex> lock(g_ldn_mutex);
  LdnNetworkConfig net{};
  net.node_count_max = max_players < 2 ? 2 : max_players > 8 ? 8 : max_players;
  net.local_communication_version = kVersion;
  const auto sec = security();
  const auto me = user();
  const s64 t0 = now_ms();
  bool created = false;
  for (u64 id : g_host_ids) {
    close_all();
    net.intent_id = intent(id);
    created = ok("open access point", ldnOpenAccessPoint()) &&
              ok("create network", ldnCreateNetwork(&sec, &me, &net)) && read_ip();
    lg::info("[wireless] host with id {:016x}: {}", id, created ? "accepted" : "refused");
    if (created) {
      break;
    }
  }
  if (!created) {
    close_all();
    return false;
  }
  g_connected = true;
  lg::info("[wireless] network created in {} ms, channel {}, id {:016x}", now_ms() - t0,
           g_network.common.channel,
           (u64)g_network.network_id.intent_id.local_communication_id);
  return true;
}

bool join(u32 host_ip) {
  if (!g_active) {
    return false;
  }
  g_scan_until = 0;
  std::lock_guard<std::mutex> lock(g_ldn_mutex);
  static LdnNetworkInfo info;
  bool found = false;
  {
    std::lock_guard<std::mutex> lock2(g_seen_mutex);
    s64 newest = 0;
    for (auto& s : g_seen) {
      if (s.info.nodes[0].ip_addr.addr == host_ip && s.when > newest) {
        info = s.info;
        newest = s.when;
        found = true;
      }
    }
  }
  if (!found) {
    lg::error("[wireless] that game is gone");
    return false;
  }
  close_all();
  const auto sec = security();
  const auto me = user();
  const s64 t0 = now_ms();
  if (!ok("open station", ldnOpenStation())) {
    return false;
  }
  // Switch 1 <-> Switch 2 fails the auth challenge (0x28cb) with option 0. Try the ConnectOption
  // bit (<=1) and both the join version and version 0, logging each, in case one combination is
  // accepted across console generations. gk_ldn_opt.txt (one decimal: 0..3) overrides the set.
  Result rc = MAKERESULT(Module_Libnx, LibnxError_NotFound);
  u32 opts[2] = {1, 0};
  s16 vers[2] = {kVersion, 0};
  int nopt = 2, nver = 2;
  if (FILE* f = fopen("sdmc:/switch/jakx/gk_ldn_opt.txt", "r")) {
    int o = 0;
    if (fscanf(f, "%d", &o) == 1 && o >= 0 && o <= 3) {
      opts[0] = (u32)(o & 1);
      vers[0] = (o & 2) ? 0 : kVersion;
      nopt = nver = 1;
      lg::info("[wireless] gk_ldn_opt.txt -> option {} version {}", opts[0], vers[0]);
    }
    fclose(f);
  }
  for (int oi = 0; oi < nopt && R_FAILED(rc); oi++) {
    for (int vi = 0; vi < nver && R_FAILED(rc); vi++) {
      rc = ldnConnect(&sec, &me, vers[vi], opts[oi], &info);
      lg::info("[wireless] connect option {} version {}: {:#x}", opts[oi], vers[vi], (u32)rc);
      if (R_FAILED(rc)) {
        ldnCloseStation();
        ldnOpenStation();
      }
    }
  }
  if (!ok("connect", rc) || !read_ip()) {
    lg::error("[wireless] could not join id {:016x}",
              (u64)info.network_id.intent_id.local_communication_id);
    close_all();
    return false;
  }
  g_connected = true;
  lg::info("[wireless] joined in {} ms, signal {}/3", now_ms() - t0, g_network.common.link_level);
  return true;
}

void leave() {
  if (!g_active) {
    return;
  }
  g_scan_until = 0;
  if (g_connected) {
    svcSleepThread(150'000'000);  // the goodbye messages must get out first
  }
  std::lock_guard<std::mutex> lock(g_ldn_mutex);
  close_all();
  g_connected = false;
  g_ip = 0;
}

bool connected() {
  check_network();
  return g_connected;
}

bool has_player(u32 player_ip) {
  if (!g_connected) {
    return false;
  }
  for (const auto& n : g_network.nodes) {
    if (n.is_connected && n.ip_addr.addr == player_ip) {
      return true;
    }
  }
  return g_network.node_count == 0;  // no list: unknown
}

void advertise(const std::vector<u8>& data) {
  if (g_connected && data.size() <= MAX_ADVERT) {
    static const u8 none = 0;
    ok("advertise", ldnSetAdvertiseData(data.empty() ? &none : data.data(),
                                        data.empty() ? 1 : data.size()));
  }
}

void keep_scanning() {
  if (g_active && !g_connected) {
    g_scan_until = now_ms() + kScanForMs;
  }
}

std::vector<Game> games() {
  std::vector<Game> out;
  std::lock_guard<std::mutex> lock(g_seen_mutex);
  const s64 now = now_ms();
  for (size_t i = 0; i < g_seen.size();) {
    const LdnNetworkInfo& n = g_seen[i].info;
    if (now - g_seen[i].when > kForgetMs) {
      g_seen.erase(g_seen.begin() + i);
      continue;
    }
    const size_t size = n.advertise_data_size;
    if (size <= sizeof(n.advertise_data)) {
      out.push_back({n.nodes[0].ip_addr.addr, {n.advertise_data, n.advertise_data + size}});
    }
    i++;
  }
  return out;
}

#else

bool available() {
  return !fake_folder().empty();
}
bool start() {
  g_active = available();
  return g_active;
}
void stop() {
  leave();
  g_active = false;
}
bool host(int) {
  g_connected = g_hosting = g_active;
  g_ip = fake_ip();
  advertise({});
  return g_connected;
}
bool join(u32 host_ip) {
  if (!g_active || !std::filesystem::exists(fake_file(fake_name(host_ip)))) {
    return false;
  }
  g_connected = true;
  g_joined = host_ip;
  g_ip = fake_ip();
  return true;
}
void leave() {
  if (g_hosting) {
    std::error_code ec;
    std::filesystem::remove(fake_file(fake_name(fake_ip())), ec);
  }
  g_connected = g_hosting = false;
  g_joined = g_ip = 0;
}
bool connected() {
  if (g_connected && !g_hosting && !std::filesystem::exists(fake_file(fake_name(g_joined)))) {
    g_connected = false;
    g_ip = 0;
  }
  return g_connected;
}
bool has_player(u32) {
  return true;
}
void advertise(const std::vector<u8>& data) {
  if (g_hosting) {
    // write + rename: the other copy must never see half a file
    const std::string f = fake_file(fake_name(g_ip));
    std::ofstream(f + ".tmp", std::ios::binary).write((const char*)data.data(), data.size());
    std::error_code ec;
    std::filesystem::rename(f + ".tmp", f, ec);
  }
}
void keep_scanning() {}
std::vector<Game> games() {
  std::vector<Game> out;
  std::error_code ec;
  for (auto& e : std::filesystem::directory_iterator(fake_folder(), ec)) {
    if (e.path().extension() == ".game") {
      std::ifstream f(e.path(), std::ios::binary);
      std::vector<u8> d((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
      out.push_back({(u32)std::stoul(e.path().stem().string()), std::move(d)});
    }
  }
  return out;
}

#endif

u32 ip() {
  return g_ip;
}

}  // namespace wireless
}  // namespace jakx

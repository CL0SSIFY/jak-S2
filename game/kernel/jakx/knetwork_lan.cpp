#include "knetwork_lan.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <random>
#include <string>
#include <vector>

#include "common/cross_sockets/XSocket.h"
#include "common/log/log.h"

#include "game/kernel/common/kmalloc.h"
#include "game/kernel/common/memory_layout.h"
#include "game/kernel/jakx/kscheme.h"
#include "game/kernel/jakx/local_wireless.h"
#include "game/runtime.h"

#ifndef _WIN32
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#endif

#ifdef __SWITCH__
// platform.cpp: bigger socket buffers than the boot log's
extern bool switch_net_lan_init();
#endif

namespace jakx {
namespace lan {
namespace {

constexpr u32 kMagic = 0x4e414c4a;  // "JLAN"
constexpr u32 kProtocol = 1;        // both consoles must run the same version
constexpr u16 kFindPort = 11101;
constexpr u16 kGamePort = 11102;
constexpr int kMaxPeers = 8;
constexpr u32 kApplicationId = 0x4a58;
constexpr u32 kNoOwner = 0xffff;
constexpr u32 kMaxMessage = 4096;
constexpr s64 kConnectTimeoutMs = 6000;
constexpr s64 kSilenceTimeoutMs = 15000;
constexpr s64 kStallMs = 2000;
constexpr s32 kWirelessConfig = 2;  // position in the list of connections, from 1
constexpr size_t kMaxQueuedOut = 512 * 1024;

// net-error / net-connect-status (scert-3-h.gc)
enum { ERR_NONE = 0, ERR_NOT_CONNECTED = 1, ERR_CONNECT_FAILED = 3, ERR_HOST_FAILED = 29,
       ERR_TOO_LARGE = 31, ERR_NOT_IMPLEMENTED = 33 };
enum { STATUS_CLOSED = 0, STATUS_OPEN = 1, STATUS_PENDING = 2, STATUS_FAILED = 3 };

enum MsgType : u8 {
  MSG_HELLO = 1,  // joiner -> contact: protocol, tcp port
  MSG_WELCOME,    // contact -> joiner: index, contact index, host index, token owner, other peers
  MSG_REJECT,
  MSG_PEER_HELLO,  // joiner -> other players: protocol, index, tcp port
  MSG_PEER_OK,
  MSG_READY,  // joiner -> all: start sending me game messages
  MSG_APP,    // message id, data
  MSG_TOKEN_REQUEST,
  MSG_TOKEN,  // owner
  MSG_TIME_REQUEST,
  MSG_TIME,
  MSG_ALIVE,
  MSG_BYE,
};

u64 g_instance = 0;  // random, tells the copies of the game apart

s64 now_ms() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

template <typename T>
T* ee(u32 addr) {
  return reinterpret_cast<T*>(g_ee_main_mem + addr);
}
bool ee_ok(u32 addr, u32 size) {
  return addr >= 0x1000 && addr < EE_MAIN_MEM_SIZE && size <= EE_MAIN_MEM_SIZE - addr;
}
u32 rd32(u32 addr) {
  u32 v = 0;
  if (ee_ok(addr, 4)) {
    memcpy(&v, ee<u8>(addr), 4);
  }
  return v;
}
void wr32(u32 addr, u32 v) {
  if (ee_ok(addr, 4)) {
    memcpy(ee<u8>(addr), &v, 4);
  }
}

// ---- sockets ---------------------------------------------------------------------------------

bool would_block() {
#ifdef _WIN32
  const int e = WSAGetLastError();
  return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS;
#else
  return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINPROGRESS || errno == EINTR;
#endif
}

void set_nonblocking(int fd) {
#ifdef _WIN32
  u_long one = 1;
  ioctlsocket(fd, FIONBIO, &one);
#else
  fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
#endif
}

void set_flag(int fd, int level, int opt) {
  int one = 1;
  setsockopt(fd, level, opt, reinterpret_cast<const char*>(&one), sizeof(one));
}

// 1 = connected, 0 = not yet, -1 = failed
int poll_connected(int fd) {
#ifdef _WIN32
  WSAPOLLFD p{};
#else
  pollfd p{};
#endif
  p.fd = fd;
  p.events = POLLOUT;
#ifdef _WIN32
  const int rc = WSAPoll(&p, 1, 0);
#else
  const int rc = poll(&p, 1, 0);
#endif
  if (rc <= 0) {
    return 0;
  }
  int err = 0;
  socklen_t len = sizeof(err);
  getsockopt(fd, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&err), &len);
  if (err != 0 || (p.revents & (POLLERR | POLLNVAL))) {
    return -1;
  }
  return (p.revents & POLLOUT) ? 1 : 0;
}

sockaddr_in make_addr(u32 ip_host_order, u16 port) {
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(ip_host_order);
  a.sin_port = htons(port);
  return a;
}

std::string ip_string(u32 ip) {
  return std::to_string(ip >> 24) + "." + std::to_string((ip >> 16) & 255) + "." +
         std::to_string((ip >> 8) & 255) + "." + std::to_string(ip & 255);
}

u32 parse_ip(const char* s) {
  in_addr a{};
  return inet_pton(AF_INET, s, &a) == 1 ? ntohl(a.s_addr) : 0;
}

// Testing two copies on one PC: OPENGOAL_LAN_ADDR=127.0.0.2 binds every socket to that address,
// OPENGOAL_LAN_PEERS=127.0.0.3 is asked for games as well (broadcasts do not reach loopback
// aliases, and some routers drop them).
u32 bind_ip() {
  static const u32 ip = [] {
    const char* e = getenv("OPENGOAL_LAN_ADDR");
    return e ? parse_ip(e) : 0u;
  }();
  return ip;
}

std::vector<u32> extra_peers() {
  std::vector<u32> out;
  if (const char* e = getenv("OPENGOAL_LAN_PEERS")) {
    std::string s = e;
    for (size_t p = 0; p <= s.size();) {
      const size_t q = std::min(s.find(',', p), s.size());
      if (const u32 ip = parse_ip(s.substr(p, q - p).c_str())) {
        out.push_back(ip);
      }
      p = q + 1;
    }
  }
  return out;
}

u32 local_ip() {
  if (wireless::active()) {
    // before there is a network: a made-up address, the game derives "Player <n>" from it
    return wireless::ip() ? wireless::ip() : 0xa9fe0001 + (u32)(g_instance % 250);
  }
  if (bind_ip()) {
    return bind_ip();
  }
#ifdef __SWITCH__
  const u32 ip = ntohl((u32)gethostid());
  return ip == INADDR_LOOPBACK ? 0 : ip;
#else
  // the address of the interface with the default route; nothing is sent
  u32 ip = 0;
  const int fd = (int)socket(AF_INET, SOCK_DGRAM, 0);
  if (fd >= 0) {
    sockaddr_in to = make_addr(0x0afffffe, 9), me{};
    socklen_t len = sizeof(me);
    if (connect(fd, (sockaddr*)&to, sizeof(to)) == 0 &&
        getsockname(fd, (sockaddr*)&me, &len) == 0) {
      ip = ntohl(me.sin_addr.s_addr);
    }
    close_socket(fd);
  }
  return ip;
#endif
}

int open_udp(u16 port) {
  const int fd = (int)socket(AF_INET, SOCK_DGRAM, 0);
  if (fd < 0) {
    lg::error("[lan] can't create a udp socket");
    return -1;
  }
  set_nonblocking(fd);
  set_flag(fd, SOL_SOCKET, SO_BROADCAST);
  set_flag(fd, SOL_SOCKET, SO_REUSEADDR);
  sockaddr_in a = make_addr(bind_ip(), port);
  if (bind(fd, (sockaddr*)&a, sizeof(a)) != 0) {
    lg::error("[lan] can't bind udp port {}", port);
    close_socket(fd);
    return -1;
  }
  return fd;
}

int send_some(int fd, const u8* data, size_t len) {
#ifdef MSG_NOSIGNAL
  return (int)send(fd, reinterpret_cast<const char*>(data), len, MSG_NOSIGNAL);
#else
  return (int)send(fd, reinterpret_cast<const char*>(data), len, 0);
#endif
}

// ---- little serializer (all consoles and PCs are little endian) --------------------------------

struct Writer {
  std::vector<u8> d;
  template <typename T>
  Writer& put(T v) {
    const size_t n = d.size();
    d.resize(n + sizeof(T));
    memcpy(d.data() + n, &v, sizeof(T));
    return *this;
  }
  Writer& bytes(const void* p, size_t n) {
    d.insert(d.end(), (const u8*)p, (const u8*)p + n);
    return *this;
  }
};

struct Reader {
  const u8* p;
  size_t n;
  bool ok = true;
  template <typename T>
  T get() {
    T v{};
    if (n < sizeof(T)) {
      ok = false;
      n = 0;
      return v;
    }
    memcpy(&v, p, sizeof(T));
    p += sizeof(T);
    n -= sizeof(T);
    return v;
  }
};

// ---- callbacks into GOAL ----------------------------------------------------------------------

struct Callback {
  u32 function = 0;
  u32 args[4] = {};
  std::vector<u8> blob;             // copied to the scratch buffer
  std::vector<std::pair<int, u32>> arg_ptrs;   // args[first] = scratch + second
  std::vector<std::pair<u32, u32>> blob_ptrs;  // *(scratch + first) = scratch + second
  std::function<void(u32)> after;   // after the callback returned, with the scratch address
};
std::deque<Callback> g_callbacks;
std::function<void(u32)> g_after;
u32 g_after_scratch = 0;

void put32(std::vector<u8>& b, u32 off, u32 v) {
  memcpy(b.data() + off, &v, 4);
}

// callback(struct*), the common shape
void queue_struct(u32 function, std::vector<u8> data) {
  if (function == 0 || function == s7.offset) {
    return;
  }
  Callback c;
  c.function = function;
  c.blob = std::move(data);
  c.arg_ptrs = {{0, 0}};
  g_callbacks.push_back(std::move(c));
}

// ---- session ----------------------------------------------------------------------------------

struct Peer {
  int fd = -1;
  bool connecting = false;  // tcp handshake not done
  bool ready = false;       // plays along: gets game messages, is in the client list
  bool acked = false;       // mesh hello answered
  bool dead = false;
  u32 ip = 0;
  u16 port = 0;  // where it accepts connections
  s64 last_recv = 0;
  std::vector<u8> in, out;
};

struct Session {
  u32 handle = 0;
  int status = STATUS_CLOSED;
  bool joined = false;  // the game is ready for messages (net-unknown-34)
  int my_index = 0;
  int host_index = 0;
  int contact = -1;  // while joining: slot of the peer we said hello to
  u32 owner = kNoOwner;
  bool hosts_wireless = false;
  int max_clients = 6;
  int listen_fd = -1;
  u16 listen_port = 0;
  Peer peers[kMaxPeers];
  s64 started = 0;
  // shared clock: network time = now_ms() + offset
  s64 offset = 0;
  s64 best_rtt = 1 << 30;
  int syncs = 0;
  s64 last_sync = 0, last_alive = 0, last_token_request = 0;
  s64 last_time = 0;
  // GOAL functions
  u32 on_connect = 0, on_disconnect = 0, on_host_change = 0, on_token = 0;
};

struct Pending {  // accepted, no hello yet
  int fd;
  u32 ip;
  s64 since;
  std::vector<u8> in;
};
struct Closing {  // we are done with it, but the last bytes must still arrive
  int fd;
  s64 since;
};

Session g_s;
std::vector<Pending> g_pending;
std::vector<Closing> g_closing;
u32 g_next_handle = 1;
u32 g_next_message_id = 1;
struct Handler {
  u32 id, function;
};
std::vector<Handler> g_handlers;
s64 g_last_update = 0;

// finding games
int g_find_fd = -1;
u32 g_exchange_callback = 0;
u32 g_find_callback = 0, g_find_user = 0;
s64 g_find_until = 0, g_find_next_send = 0;
std::vector<u64> g_found;

u32 g_config_list = 0;

struct UdpPacket {
  u32 ip;
  u16 port;
  std::vector<u8> data;
};
int g_race_fd = -1;
std::deque<UdpPacket> g_race_in;

void init_sockets() {
#ifdef _WIN32
  static bool done = false;
  if (!done) {
    done = true;
    WSADATA d;
    WSAStartup(MAKEWORD(2, 2), &d);
  }
#elif defined(__SWITCH__)
  switch_net_lan_init();
#endif
  if (!g_instance) {
    std::random_device rd;
    g_instance = ((u64)rd() << 32) ^ rd() ^ (u64)now_ms() ^ ((u64)local_ip() << 16);
  }
}

void close_soon(int fd) {
  if (fd >= 0) {
#ifdef _WIN32
    ::shutdown(fd, SD_SEND);
#else
    ::shutdown(fd, SHUT_WR);
#endif
    g_closing.push_back({fd, now_ms()});
  }
}

void flush(Peer& p) {
  while (p.fd >= 0 && !p.connecting && !p.dead && !p.out.empty()) {
    const int n = send_some(p.fd, p.out.data(), p.out.size());
    if (n > 0) {
      p.out.erase(p.out.begin(), p.out.begin() + n);
    } else {
      p.dead = !would_block() || p.out.size() > kMaxQueuedOut;
      return;
    }
  }
}

void send_msg(Peer& p, u8 type, const std::vector<u8>& body = {}) {
  if (p.fd < 0 || p.dead) {
    return;
  }
  Writer w;
  w.put<u16>((u16)(body.size() + 1)).put<u8>(type).bytes(body.data(), body.size());
  p.out.insert(p.out.end(), w.d.begin(), w.d.end());
  flush(p);
}

template <typename F>
void each_ready(F f) {
  for (int i = 0; i < kMaxPeers; i++) {
    if (g_s.peers[i].fd >= 0 && g_s.peers[i].ready && !g_s.peers[i].dead) {
      f(i, g_s.peers[i]);
    }
  }
}

u32 client_mask() {
  u32 mask = g_s.status == STATUS_OPEN ? 1u << g_s.my_index : 0;
  each_ready([&](int i, Peer&) { mask |= 1u << i; });
  return mask;
}

// the lowest index decides who gets the free token
int arbiter() {
  const u32 mask = client_mask();
  for (int i = 0; i < kMaxPeers; i++) {
    if (mask & (1u << i)) {
      return i;
    }
  }
  return g_s.my_index;
}

s64 net_time() {
  const s64 t = std::max(now_ms() + g_s.offset, g_s.last_time);  // never backwards
  g_s.last_time = t;
  return t;
}

void queue_token_callback() {
  std::vector<u8> d(20);  // net-token-ownership-notify-data
  put32(d, 0, g_s.handle);
  put32(d, 8, g_s.owner);
  put32(d, 16, s7.offset);
  queue_struct(g_s.on_token, std::move(d));
}

void set_owner(u32 owner) {
  if (g_s.owner != owner) {
    g_s.owner = owner;
    lg::info("[lan] session master is now {}", (int)owner);
    if (g_s.joined) {
      queue_token_callback();
    }
  }
}

void queue_client_callback(u32 function, int index, u32 ip, int status) {
  std::vector<u8> d(48);  // net-type-client-connect-callback-data + the ip string
  put32(d, 0, g_s.handle);
  put32(d, 4, index);
  put32(d, 12, status);
  const std::string s = ip_string(ip);
  memcpy(d.data() + 24, s.c_str(), s.size() + 1);
  queue_struct(function, std::move(d));
  if (!g_callbacks.empty() && g_callbacks.back().function == function) {
    g_callbacks.back().blob_ptrs = {{8, 24}};
  }
}

void close_session() {
  for (auto& p : g_s.peers) {
    if (p.fd >= 0) {
      send_msg(p, MSG_BYE);
      close_soon(p.fd);
    }
  }
  for (auto& p : g_pending) {
    close_socket(p.fd);
  }
  g_pending.clear();
  if (g_s.listen_fd >= 0) {
    close_socket(g_s.listen_fd);
  }
  if (g_s.handle) {
    lg::info("[lan] session closed");
  }
  g_s = Session();
  wireless::leave();
}

void drop_peer(int i, const char* why) {
  Peer& p = g_s.peers[i];
  if (p.fd < 0) {
    return;
  }
  lg::info("[lan] player {} ({}) left: {}", i, ip_string(p.ip), why);
  const bool was_ready = p.ready;
  const u32 ip = p.ip;
  close_soon(p.fd);
  p = Peer();
  if (g_s.status == STATUS_PENDING) {
    if (i == g_s.contact) {
      g_s.status = STATUS_FAILED;
    }
    return;
  }
  if (!was_ready) {
    return;
  }
  // the order matters: the game checks "did the session master leave?" in this callback
  queue_client_callback(g_s.on_disconnect, i, ip, 1);
  if (g_s.owner == (u32)i) {
    set_owner(kNoOwner);  // the game asks for the free token by itself
  }
  if (g_s.host_index == i) {
    g_s.host_index = arbiter();
    std::vector<u8> d(12);  // net-peer-to-peer-host-change-data
    put32(d, 0, g_s.handle);
    put32(d, 4, g_s.host_index);
    queue_struct(g_s.on_host_change, std::move(d));
  }
}

bool start_listening() {
  for (int attempt = 0; attempt < 2; attempt++) {
    const int fd = (int)socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
      break;
    }
#ifndef _WIN32
    set_flag(fd, SOL_SOCKET, SO_REUSEADDR);
#endif
    set_nonblocking(fd);
    // port taken (another copy on this computer): let the system pick one
    sockaddr_in a = make_addr(bind_ip(), attempt == 0 ? kGamePort : 0);
    if (bind(fd, (sockaddr*)&a, sizeof(a)) == 0 && listen(fd, 8) == 0) {
      socklen_t len = sizeof(a);
      getsockname(fd, (sockaddr*)&a, &len);
      g_s.listen_fd = fd;
      g_s.listen_port = ntohs(a.sin_port);
      return true;
    }
    close_socket(fd);
  }
  lg::error("[lan] can't open the game port");
  return false;
}

int start_connect(u32 ip, u16 port) {
  const int fd = (int)socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) {
    return -1;
  }
  set_nonblocking(fd);
  set_flag(fd, TCP_SOCKET_LEVEL, TCP_NODELAY);
  if (bind_ip()) {
    sockaddr_in me = make_addr(bind_ip(), 0);
    bind(fd, (sockaddr*)&me, sizeof(me));
  }
  sockaddr_in a = make_addr(ip, port);
  if (connect(fd, (sockaddr*)&a, sizeof(a)) != 0 && !would_block()) {
    close_socket(fd);
    return -1;
  }
  return fd;
}

void add_peer(int i, int fd, u32 ip, u16 port, bool connecting) {
  Peer p;
  p.fd = fd;
  p.ip = ip;
  p.port = port;
  p.connecting = connecting;
  p.last_recv = now_ms();
  g_s.peers[i] = std::move(p);
}

void request_time(Peer& p) {
  g_s.last_sync = now_ms();
  send_msg(p, MSG_TIME_REQUEST, Writer().put<s64>(g_s.last_sync).d);
}

void got_time(Reader& r) {
  const s64 sent = r.get<s64>(), theirs = r.get<s64>(), now = now_ms();
  if (!r.ok || sent > now) {
    return;
  }
  const s64 rtt = now - sent;
  const s64 offset = theirs + rtt / 2 - now;
  if (g_s.status == STATUS_PENDING) {
    if (rtt < g_s.best_rtt) {
      g_s.best_rtt = rtt;
      g_s.offset = offset;
    }
    g_s.syncs++;
  } else if (rtt <= 2 * g_s.best_rtt + 4) {
    // clocks drift slowly: nudge, never jump
    g_s.offset += std::clamp<s64>(offset - g_s.offset, -1, 1);
  }
}

// returns false if the connection must be dropped
bool handle_message(int i, u8 type, Reader r) {
  Peer& p = g_s.peers[i];
  switch (type) {
    case MSG_WELCOME: {
      if (g_s.status != STATUS_PENDING || i != g_s.contact) {
        return false;
      }
      const int mine = r.get<u8>(), theirs = r.get<u8>(), host = r.get<u8>();
      const u32 owner = r.get<u32>();
      const int count = r.get<u8>();
      if (!r.ok || mine >= kMaxPeers || theirs >= kMaxPeers || mine == theirs) {
        return false;
      }
      // move the contact from its temporary slot to its real index
      Peer contact = std::move(p);
      p = Peer();
      contact.acked = true;
      g_s.peers[theirs] = std::move(contact);
      g_s.contact = theirs;
      g_s.my_index = mine;
      g_s.host_index = host;
      g_s.owner = owner;
      for (int k = 0; k < count; k++) {
        const int idx = r.get<u8>();
        const u32 ip = r.get<u32>();
        const u16 port = r.get<u16>();
        if (!r.ok || idx >= kMaxPeers || idx == mine || idx == theirs) {
          break;
        }
        const int fd = start_connect(ip, port);
        if (fd >= 0) {
          add_peer(idx, fd, ip, port, true);
          send_msg(g_s.peers[idx], MSG_PEER_HELLO,
                   Writer().put<u32>(kMagic).put<u32>(kProtocol).put<u8>(mine)
                       .put<u16>(g_s.listen_port).d);
        }
      }
      lg::info("[lan] accepted as player {} by player {}, {} others", mine, theirs, count);
      request_time(g_s.peers[theirs]);
      return true;
    }
    case MSG_REJECT:
      lg::warn("[lan] the other console refused: game full or different version");
      return false;
    case MSG_PEER_OK:
      p.acked = true;
      return true;
    case MSG_READY:
      if (!p.ready) {
        p.ready = true;
        lg::info("[lan] player {} ({}) joined", i, ip_string(p.ip));
        queue_client_callback(g_s.on_connect, i, p.ip, 4);
      }
      return true;
    case MSG_APP: {
      const u32 id = r.get<u32>();
      if (!r.ok || r.n == 0 || r.n > kMaxMessage) {
        return false;
      }
      for (const auto& h : g_handlers) {
        if (h.id == id) {
          Callback c;
          c.function = h.function;
          c.args[0] = (u32)r.n;
          c.args[1] = g_s.handle;
          c.args[2] = i;
          c.blob.assign(r.p, r.p + r.n);
          c.arg_ptrs = {{3, 0}};
          g_callbacks.push_back(std::move(c));
        }
      }
      return true;
    }
    case MSG_TOKEN_REQUEST:
      if (arbiter() == g_s.my_index) {
        if (g_s.owner == kNoOwner) {
          set_owner(i);
          each_ready([&](int, Peer& q) { send_msg(q, MSG_TOKEN, Writer().put<u32>(i).d); });
        } else {
          send_msg(p, MSG_TOKEN, Writer().put<u32>(g_s.owner).d);
        }
      }
      return true;
    case MSG_TOKEN: {
      const u32 owner = r.get<u32>();
      if (r.ok && (owner < (u32)kMaxPeers || owner == kNoOwner)) {
        set_owner(owner);
      }
      return r.ok;
    }
    case MSG_TIME_REQUEST: {
      const s64 sent = r.get<s64>();
      send_msg(p, MSG_TIME, Writer().put<s64>(sent).put<s64>(net_time()).d);
      return true;
    }
    case MSG_TIME:
      got_time(r);
      if (g_s.status == STATUS_PENDING && g_s.syncs < 6) {
        request_time(p);
      }
      return true;
    case MSG_ALIVE:
      return true;
    case MSG_BYE:
    default:
      return false;
  }
}

// first complete message in the buffer; size 0 = none yet
size_t next_message(const std::vector<u8>& in, size_t pos, u8* type, Reader* body) {
  if (in.size() < pos + 3) {
    return 0;
  }
  u16 len;
  memcpy(&len, in.data() + pos, 2);
  if (len == 0 || in.size() < pos + 2 + len) {
    return 0;
  }
  *type = in[pos + 2];
  *body = Reader{in.data() + pos + 3, (size_t)len - 1};
  return 2 + (size_t)len;
}

// The game calls us on a GOAL stack, inside the emulated memory. The Switch 1 system can't transfer
// socket data to or from there (same limit as FIX 7u in kmemcard.cpp): an 8 KB recv always failed,
// so every LAN connection looked closed. Socket data therefore goes through this normal memory.
// Only the game thread uses it.
alignas(0x1000) u8 g_io_buf[8192];

// false = closed or broken
bool receive(int fd, std::vector<u8>& in) {
  u8* const buf = g_io_buf;
  for (int k = 0; k < 64; k++) {
    const int n = (int)recv(fd, reinterpret_cast<char*>(buf), sizeof(g_io_buf), 0);
    if (n > 0) {
      in.insert(in.end(), buf, buf + n);
      if (n < (int)sizeof(g_io_buf)) {
        return true;
      }
    } else if (n < 0 && would_block()) {
      return true;
    } else {
#ifndef _WIN32
      if (n < 0) {
        lg::warn("[lan] reading failed, error {}", errno);
      }
#endif
      return false;
    }
  }
  return true;
}

void accept_new() {
  while (g_s.listen_fd >= 0) {
    sockaddr_in a{};
    socklen_t len = sizeof(a);
    const int fd = (int)accept(g_s.listen_fd, (sockaddr*)&a, &len);
    if (fd < 0) {
      break;
    }
    set_nonblocking(fd);
    set_flag(fd, TCP_SOCKET_LEVEL, TCP_NODELAY);
    if (g_pending.size() >= 16) {
      close_socket(fd);
      continue;
    }
    g_pending.push_back({fd, ntohl(a.sin_addr.s_addr), now_ms(), {}});
  }
}

void handle_pending() {
  for (size_t k = 0; k < g_pending.size();) {
    Pending& q = g_pending[k];
    bool alive = receive(q.fd, q.in);
    u8 type = 0;
    Reader r{nullptr, 0};
    const size_t used = next_message(q.in, 0, &type, &r);
    if (!used) {
      if (!alive || q.in.size() > 64 || now_ms() - q.since > kConnectTimeoutMs) {
        close_socket(q.fd);
        g_pending.erase(g_pending.begin() + k);
      } else {
        k++;
      }
      continue;
    }
    const Pending conn = q;  // r points into conn's twin, read it before erasing
    const u32 magic = r.get<u32>(), protocol = r.get<u32>();
    int index = -1;
    u16 port = 0;
    if (type == MSG_PEER_HELLO) {
      index = r.get<u8>();
      port = r.get<u16>();
      if (index >= kMaxPeers || index == g_s.my_index || g_s.peers[index].fd >= 0) {
        index = -1;
      }
    } else if (type == MSG_HELLO) {
      port = r.get<u16>();
      for (int i = 0; i < g_s.max_clients && index < 0; i++) {
        if (i != g_s.my_index && g_s.peers[i].fd < 0) {
          index = i;
        }
      }
    }
    const bool ok = r.ok && magic == kMagic && protocol == kProtocol &&
                    g_s.status == STATUS_OPEN && index >= 0;
    g_pending.erase(g_pending.begin() + k);
    if (!ok) {
      lg::warn("[lan] refused a player from {}", ip_string(conn.ip));
      Peer tmp;
      tmp.fd = conn.fd;
      send_msg(tmp, MSG_REJECT);
      close_soon(conn.fd);
      continue;
    }
    add_peer(index, conn.fd, conn.ip, port, false);
    Peer& p = g_s.peers[index];
    p.in.assign(conn.in.begin() + used, conn.in.end());
    if (type == MSG_PEER_HELLO) {
      send_msg(p, MSG_PEER_OK);
      continue;
    }
    Writer w, others;
    u8 count = 0;
    each_ready([&](int i, Peer& o) {
      others.put<u8>(i).put<u32>(o.ip).put<u16>(o.port);
      count++;
    });
    w.put<u8>(index).put<u8>(g_s.my_index).put<u8>(g_s.host_index).put<u32>(g_s.owner);
    w.put<u8>(count).bytes(others.d.data(), others.d.size());
    send_msg(p, MSG_WELCOME, w.d);
  }
}

void update_peers() {
  const s64 now = now_ms();
  if (now - g_last_update > kStallMs) {
    // we were the ones who slept (loading, HOME menu): give the others a new chance
    for (auto& p : g_s.peers) {
      p.last_recv = now;
    }
  }
  for (int i = 0; i < kMaxPeers; i++) {
    Peer& p = g_s.peers[i];
    if (p.fd < 0) {
      continue;
    }
    if (p.connecting) {
      const int c = poll_connected(p.fd);
      if (c < 0 || (c == 0 && now - p.last_recv > kConnectTimeoutMs)) {
        drop_peer(i, "no answer");
        continue;
      }
      if (c == 0) {
        continue;
      }
      p.connecting = false;
      p.last_recv = now;
    }
    const size_t before = p.in.size();
    bool alive = receive(p.fd, p.in);
    if (p.in.size() != before) {
      p.last_recv = now;
    }
    // WELCOME moves the peer to another slot, so work on a copy of the buffer
    std::vector<u8> in = std::move(p.in);
    p.in.clear();
    size_t pos = 0;
    u8 type;
    Reader r{nullptr, 0};
    int slot = i;
    while (size_t used = next_message(in, pos, &type, &r)) {
      const bool keep = handle_message(slot, type, r);
      pos += used;
      if (!keep) {
        alive = false;
        break;
      }
      if (type == MSG_WELCOME) {
        slot = g_s.contact;
      }
    }
    Peer& q = g_s.peers[slot];
    in.erase(in.begin(), in.begin() + pos);
    q.in = std::move(in);
    flush(q);
    if (!alive) {
      drop_peer(slot, "disconnected");
    } else if (q.dead) {
      drop_peer(slot, "connection broken");
    } else if (now - q.last_recv > kSilenceTimeoutMs) {
      drop_peer(slot, "silent for too long");
    }
    if (slot > i && type == MSG_WELCOME) {
      break;  // handled this frame already
    }
  }
}

void update_session() {
  const s64 now = now_ms();
  if (g_s.status == STATUS_PENDING) {
    bool done = g_s.syncs >= 6;
    for (int i = 0; i < kMaxPeers; i++) {
      done &= g_s.peers[i].fd < 0 || g_s.peers[i].acked;
    }
    if (done) {
      for (auto& p : g_s.peers) {
        p.ready = p.fd >= 0;
      }
      g_s.status = STATUS_OPEN;
      g_s.contact = -1;
      lg::info("[lan] connected, ping {} ms", g_s.best_rtt);
    } else if (now - g_s.started > 2 * kConnectTimeoutMs) {
      lg::warn("[lan] joining took too long");
      g_s.status = STATUS_FAILED;
    }
  } else if (g_s.status == STATUS_OPEN) {
    if (now - g_s.last_alive > 1000) {
      g_s.last_alive = now;
      each_ready([](int, Peer& p) { send_msg(p, MSG_ALIVE); });
      const int a = arbiter();
      if (a != g_s.my_index) {
        request_time(g_s.peers[a]);
      }
    }
  }
}

void update_closing() {
  const s64 now = now_ms();
  for (size_t k = 0; k < g_closing.size();) {
    std::vector<u8> rest;
    if (!receive(g_closing[k].fd, rest) || now - g_closing[k].since > 2000) {
      close_socket(g_closing[k].fd);
      g_closing.erase(g_closing.begin() + k);
    } else {
      k++;
    }
  }
}

// ---- finding games ----------------------------------------------------------------------------
// query: magic, protocol, 'Q', asker
// reply: magic, protocol, 'R', host instance, tcp port, clients, max clients, details

void send_find(const std::vector<u8>& d, u32 ip, u16 port) {
  sockaddr_in a = make_addr(ip, port);
  sendto(g_find_fd, reinterpret_cast<const char*>(d.data()), d.size(), 0, (sockaddr*)&a,
         sizeof(a));
}

// ask the game for its details and pass on the finished reply
void describe_game(std::function<void(const std::vector<u8>&)> send) {
  if (g_exchange_callback == 0 || g_s.status != STATUS_OPEN) {
    return;
  }
  Callback c;  // net-lanfind-exchange-callback(in-args, out-args)
  c.function = g_exchange_callback;
  constexpr u32 kOut = 192;
  c.blob.resize(kOut + 16);
  put32(c.blob, 0, g_s.handle);
  put32(c.blob, 8 + 24, kApplicationId);
  c.arg_ptrs = {{0, 0}, {1, kOut}};
  c.after = [send](u32 scratch) {
    const u32 size = rd32(scratch + kOut + 4), data = rd32(scratch + kOut + 8);
    if (rd32(scratch + kOut) != 1 || size > 1024 || !ee_ok(data, size)) {
      return;
    }
    Writer w;
    w.put<u32>(kMagic).put<u32>(kProtocol).put<u8>('R').put<u64>(g_instance);
    w.put<u16>(g_s.listen_port);
    int clients = 0;
    for (u32 m = client_mask(); m; m >>= 1) {
      clients += m & 1;
    }
    w.put<u8>(clients).put<u8>(g_s.max_clients).bytes(ee<u8>(data), size);
    send(w.d);
  };
  g_callbacks.push_back(std::move(c));
}

void answer_query(u32 ip, u16 port) {
  describe_game([ip, port](const std::vector<u8>& d) {
    if (g_find_fd >= 0) {
      send_find(d, ip, port);
    }
  });
}

void got_game(u32 ip, Reader& r) {
  const u64 instance = r.get<u64>();
  const u16 port = r.get<u16>();
  const u8 clients = r.get<u8>(), max_clients = r.get<u8>();
  if (!r.ok || instance == g_instance || g_find_callback == 0 || now_ms() > g_find_until ||
      std::find(g_found.begin(), g_found.end(), instance) != g_found.end()) {
    return;
  }
  g_found.push_back(instance);
  lg::info("[lan] found a game at {}:{}", ip_string(ip), port);
  constexpr u32 kDetails = 192;
  std::vector<u8> d(kDetails + r.n + 16);  // net-lanfind-callback-data-args + details
  const u16 counts[2] = {clients, max_clients};
  memcpy(d.data(), counts, 4);
  put32(d, 8 + 24, kApplicationId);
  put32(d, 8 + 28, 1);  // peer-address: external
  const std::string s = ip_string(ip);
  memcpy(d.data() + 8 + 32, s.c_str(), s.size() + 1);
  put32(d, 8 + 48, port);
  memcpy(d.data() + 8 + 60, "JakX", 5);
  put32(d, 172, (u32)r.n);
  put32(d, 180, g_find_user);
  memcpy(d.data() + kDetails, r.p, r.n);
  queue_struct(g_find_callback, std::move(d));
  if (!g_callbacks.empty()) {
    g_callbacks.back().blob_ptrs = {{176, kDetails}};
  }
}

// local wireless: the host's network carries the same reply, nobody has to ask
void update_wireless() {
  static s64 last_advert = 0;
  static bool advertised = false;
  const s64 now = now_ms();
  if (g_s.handle && g_s.status == STATUS_OPEN && !wireless::connected()) {
    for (int i = 0; i < kMaxPeers; i++) {
      drop_peer(i, "wireless network lost");
    }
  } else if (g_s.handle) {
    for (int i = 0; i < kMaxPeers; i++) {
      if (g_s.peers[i].ready && !wireless::has_player(g_s.peers[i].ip)) {
        drop_peer(i, "left the wireless network");
      }
    }
  }
  if (g_s.hosts_wireless && now - last_advert > 1000) {
    last_advert = now;
    if (g_exchange_callback) {
      advertised = true;
      describe_game([](const std::vector<u8>& d) {
        if (g_s.hosts_wireless) {
          wireless::advertise(d);
        }
      });
    } else if (advertised) {
      advertised = false;  // the race is on: nobody can join
      wireless::advertise({});
    }
  }
  if (now < g_find_until) {
    wireless::keep_scanning();
    for (auto& g : wireless::games()) {
      Reader r{g.advert.data(), g.advert.size()};
      if (r.get<u32>() == kMagic && r.get<u32>() == kProtocol && r.get<u8>() == 'R') {
        got_game(g.ip, r);
      }
    }
  }
}

void update_find() {
  if (wireless::active()) {
    update_wireless();
    return;
  }
  if (g_find_fd < 0) {
    return;
  }
  const s64 now = now_ms();
  if (now < g_find_until && now >= g_find_next_send) {
    g_find_next_send = now + 200;
    Writer w;
    w.put<u32>(kMagic).put<u32>(kProtocol).put<u8>('Q').put<u64>(g_instance);
    send_find(w.d, 0xffffffff, kFindPort);
    if (const u32 ip = local_ip()) {
      send_find(w.d, ip | 0xff, kFindPort);  // for systems that drop the general broadcast
    }
    for (u32 ip : extra_peers()) {
      send_find(w.d, ip, kFindPort);
    }
  }
  std::vector<std::pair<u32, u16>> askers;
  for (int k = 0; k < 64; k++) {
    u8* const buf = g_io_buf;
    sockaddr_in a{};
    socklen_t len = sizeof(a);
    const int n = (int)recvfrom(g_find_fd, reinterpret_cast<char*>(buf), sizeof(g_io_buf), 0,
                                (sockaddr*)&a, &len);
    if (n < 0) {
      break;
    }
    Reader r{buf, (size_t)n};
    if (r.get<u32>() != kMagic || r.get<u32>() != kProtocol) {
      continue;
    }
    const u32 ip = ntohl(a.sin_addr.s_addr);
    const u16 port = ntohs(a.sin_port);
    const u8 kind = r.get<u8>();
    if (kind == 'R') {
      got_game(ip, r);
    } else if (kind == 'Q' && r.get<u64>() != g_instance && askers.size() < 8 &&
               std::find(askers.begin(), askers.end(), std::pair(ip, port)) == askers.end()) {
      askers.push_back({ip, port});  // asked twice (two broadcast addresses): answer once
    }
  }
  for (auto& [ip, port] : askers) {
    answer_query(ip, port);
  }
}

u32 net_update() {
  update_find();
  update_closing();
  if (g_s.handle) {
    accept_new();
    handle_pending();
    update_peers();
    update_session();
  }
  g_last_update = now_ms();
  return ERR_NONE;
}

// ---- the DME calls -----------------------------------------------------------------------------

u32 net_host(u32 in, u32 out) {
  close_session();
  const int max_clients = std::clamp<int>(rd32(in + 44), 2, kMaxPeers);
  if ((wireless::active() && !wireless::host(max_clients)) || !start_listening()) {
    return ERR_HOST_FAILED;
  }
  g_s.hosts_wireless = wireless::active();
  g_s.handle = g_next_handle++;
  g_s.status = STATUS_OPEN;
  g_s.max_clients = max_clients;
  g_s.on_connect = rd32(in + 20);
  g_s.on_disconnect = rd32(in + 28);
  g_s.on_token = rd32(in + 168);
  g_s.started = g_last_update = now_ms();
  g_s.offset = 1000 - g_s.started;  // the shared clock starts at one second
  wr32(out + 0, 1);
  wr32(out + 4, ERR_NONE);
  wr32(out + 8, g_s.handle);
  lg::info("[lan] hosting at {}:{}", ip_string(local_ip()), g_s.listen_port);
  return ERR_NONE;
}

u32 net_connect(u32 in, u32 out) {
  close_session();
  char addr[17] = {};
  if (!ee_ok(in, 356)) {
    return ERR_CONNECT_FAILED;
  }
  memcpy(addr, ee<u8>(in + 8 + 4 + 4), 16);
  const u32 ip = parse_ip(addr);
  const u16 port = (u16)rd32(in + 8 + 4 + 20);
  if (!ip || !port || (wireless::active() && !wireless::join(ip)) || !start_listening()) {
    return ERR_CONNECT_FAILED;
  }
  const int fd = start_connect(ip, port);
  if (fd < 0) {
    close_session();
    return ERR_CONNECT_FAILED;
  }
  g_s.handle = g_next_handle++;
  g_s.status = STATUS_PENDING;
  g_s.my_index = -1;
  g_s.max_clients = 6;
  g_s.on_connect = rd32(in + 180);
  g_s.on_disconnect = rd32(in + 188);
  g_s.on_host_change = rd32(in + 196);
  g_s.on_token = rd32(in + 332);
  g_s.started = g_last_update = now_ms();
  g_s.contact = 0;
  add_peer(0, fd, ip, port, true);
  send_msg(g_s.peers[0], MSG_HELLO,
           Writer().put<u32>(kMagic).put<u32>(kProtocol).put<u16>(g_s.listen_port).d);
  wr32(out + 0, 1);
  wr32(out + 4, ERR_NONE);
  wr32(out + 8, g_s.handle);
  lg::info("[lan] joining {}:{}", addr, port);
  return ERR_NONE;
}

u32 net_send(u32 in, u32 out) {
  if (ee_ok(out, 48)) {
    memset(ee<u8>(out), 0, 48);
  }
  if (g_s.status != STATUS_OPEN || rd32(in) != g_s.handle) {
    wr32(out, ERR_NOT_CONNECTED);
    return ERR_NOT_CONNECTED;
  }
  const u32 id = rd32(in + 8), size = rd32(in + 56), data = rd32(in + 60);
  const s32 target = (s32)rd32(in + 12);
  if (size == 0 || size > kMaxMessage || !ee_ok(data, size)) {
    wr32(out, ERR_TOO_LARGE);
    return ERR_TOO_LARGE;
  }
  u32 mask = 0xff;
  if (target == 256) {
    mask = rd32(in + 16);
  } else if (target >= 0) {
    mask = target < kMaxPeers ? 1u << target : 0;
  }
  Writer w;
  w.put<u32>(id).bytes(ee<u8>(data), size);
  each_ready([&](int i, Peer& p) {
    if (mask & (1u << i)) {
      send_msg(p, MSG_APP, w.d);
    }
  });
  return ERR_NONE;
}

bool valid(u32 handle) {
  return handle != 0 && handle == g_s.handle;
}

void copy_ip(u32 out, u32 ip) {
  if (ee_ok(out, 16)) {
    const std::string s = ip_string(ip);
    memset(ee<u8>(out), 0, 16);
    memcpy(ee<u8>(out), s.c_str(), std::min<size_t>(s.size(), 15));
  }
}

}  // namespace

void init_globals() {
  close_session();
  g_callbacks.clear();
  g_after = nullptr;
  g_exchange_callback = 0;
  g_find_callback = 0;
  g_handlers.clear();
  g_config_list = 0;
}

u64 scert_call(u32 id, u32 a0, u32 a1, u32 a2) {
  switch (id) {
    case 1:  // get-application-id
      return kApplicationId;
    case 2:  // keys: nothing is encrypted here
    case 4:
    case 5:  // scert-init-*
    case 6:
    case 7:
    case 8:
    case 10:
    case 21:  // net-set-memory-callbacks
    case 35:  // net-ping-client, internet games only
      return 0;
    case 15: {  // net-register-message-callback(id*, function)
      const u32 msg = g_next_message_id++;
      wr32(a0, msg);
      g_handlers.push_back({msg, a1});
      return 0;
    }
    case 19:
      return net_send(a0, a1);
    case 22:  // *-in-params-defaults
    case 25:
    case 27:
    case 92:
      wr32(a0, 1);
      return 0;
    case 23:  // net-initialize
      init_sockets();
      g_handlers.clear();
      g_next_message_id = 1;
      if (g_find_fd < 0) {
        g_find_fd = open_udp(kFindPort);
      }
      wr32(a1, 1);
      wr32(a1 + 4, ERR_NONE);
      return 0;
    case 26:
      return net_connect(a0, a1);
    case 28:
      return net_host(a0, a1);
    case 34:  // net-unknown-34(handle, 1): the game is about to handle messages
      if (valid(a0) && !g_s.joined) {
        g_s.joined = true;
        each_ready([](int, Peer& p) { send_msg(p, MSG_READY); });
        if (g_s.owner != kNoOwner) {
          queue_token_callback();
        }
      }
      return 0;
    case 38: {  // net-get-local-ip(string)
      const u32 ip = local_ip();
      copy_ip(a0, ip);
      return ip ? 0 : ERR_NOT_CONNECTED;
    }
    case 40: {  // net-get-client-ip(string, handle, index)
      if (!valid(a1) || a2 >= (u32)kMaxPeers) {
        return ERR_NOT_CONNECTED;
      }
      if ((int)a2 == g_s.my_index) {
        copy_ip(a0, local_ip());
        return 0;
      }
      if (g_s.peers[a2].fd < 0) {
        return ERR_NOT_CONNECTED;
      }
      copy_ip(a0, g_s.peers[a2].ip);
      return 0;
    }
    case 41:  // net-get-my-client-index(out, handle)
      wr32(a0, valid(a1) ? g_s.my_index : 0);
      return valid(a1) ? 0 : ERR_NOT_CONNECTED;
    case 42:  // net-get-session-master(handle, out)
      wr32(a1, valid(a0) ? g_s.host_index : 0);
      return valid(a0) ? 0 : ERR_NOT_CONNECTED;
    case 44:  // net-get-time(handle, out)
      wr32(a1, (u32)(valid(a0) ? net_time() : 0));
      return 0;
    case 45: {  // net-get-connection-status(out, handle)
      const u32 n = [] {
        u32 c = 0;
        for (u32 m = client_mask(); m; m >>= 1) {
          c += m & 1;
        }
        return c;
      }();
      wr32(a0, valid(a1) ? g_s.status : STATUS_CLOSED);
      wr32(a0 + 4, n);
      wr32(a0 + 8, n);
      return 0;
    }
    case 46: {  // net-get-num-clients(out, handle)
      u32 n = 0;
      for (u32 m = valid(a1) ? client_mask() : 0; m; m >>= 1) {
        n += m & 1;
      }
      wr32(a0, n);
      return 0;
    }
    case 51:
      return net_update();
    case 52:  // net-get-update-errors(out)
      if (ee_ok(a0, 40)) {
        memset(ee<u8>(a0 + 4), 0, 36);
      }
      return 0;
    case 55: {  // net-disconnect(params)
      const u32 callback = rd32(a0 + 8);
      std::vector<u8> d(20);  // net-type-disconnect-callback-data
      put32(d, 0, rd32(a0));
      if (valid(rd32(a0))) {
        close_session();
      }
      queue_struct(callback, std::move(d));
      return 0;
    }
    case 56:  // net-close
      close_session();
      g_exchange_callback = 0;
      g_find_callback = 0;
      g_handlers.clear();
      g_callbacks.clear();
      if (g_find_fd >= 0) {
        close_socket(g_find_fd);
        g_find_fd = -1;
      }
      return 0;
    case 59:  // net-get-token-owner(handle, token, out)
      wr32(a2, valid(a0) ? g_s.owner : kNoOwner);
      return valid(a0) ? 0 : ERR_NOT_CONNECTED;
    case 60:  // net-tokens-ready(handle, out)
      wr32(a1, valid(a0) && g_s.status == STATUS_OPEN);
      return valid(a0) ? 0 : ERR_NOT_CONNECTED;
    case 61:  // net-request-token(handle, token)
      if (!valid(a0)) {
        return ERR_NOT_CONNECTED;
      }
      if (g_s.owner == kNoOwner) {
        const int a = arbiter();
        if (a == g_s.my_index) {
          set_owner(a);
          each_ready([&](int, Peer& p) { send_msg(p, MSG_TOKEN, Writer().put<u32>(a).d); });
        } else if (now_ms() - g_s.last_token_request > 250) {
          g_s.last_token_request = now_ms();
          send_msg(g_s.peers[a], MSG_TOKEN_REQUEST);
        }
      }
      return 0;
    case 69: {  // net-get-client-list(handle, net-client-list)
      if (ee_ok(a1, 44)) {
        memset(ee<u8>(a1), 0, 44);
        wr32(a1, 256);
        wr32(a1 + 4, valid(a0) ? client_mask() : 0);
        wr32(a1 + 40, kMaxPeers);
      }
      return 0;
    }
    case 86:  // net-unknown-86(handle): give up joining
      if (valid(a0)) {
        close_session();
      }
      return 0;
    case 89:  // net-lanfind-set-exchange-callback(enable, function, user)
      g_exchange_callback = a0 ? a1 : 0;
      return 0;
    case 90:  // net-lanfind(params)
      g_find_callback = rd32(a0 + 24);
      g_find_user = rd32(a0 + 28);
      g_found.clear();
      g_find_next_send = 0;
      g_find_until = now_ms() + 900;
      return 0;
    // medius/mgcl are the internet servers: they must start and stop, but never connect
    case 110:
    case 111:
    case 158:
    case 189:
    case 191:
    case 247:
    case 259:
    case 269:
      return 0;
    default: {
      static bool warned[300] = {};
      if (id < 300 && !warned[id]) {
        warned[id] = true;
        lg::warn("[lan] network function {} is not implemented", id);
      }
      return ERR_NOT_IMPLEMENTED;
    }
  }
}

u64 next_callback(u32 scratch, u32 args) {
  if (g_after) {
    auto f = std::move(g_after);
    g_after = nullptr;
    f(g_after_scratch);
  }
  while (!g_callbacks.empty()) {
    Callback c = std::move(g_callbacks.front());
    g_callbacks.pop_front();
    if (c.function == 0 || c.function == s7.offset || c.blob.size() > SCRATCH_SIZE ||
        !ee_ok(scratch, SCRATCH_SIZE)) {
      continue;
    }
    memcpy(ee<u8>(scratch), c.blob.data(), c.blob.size());
    for (auto& [at, to] : c.blob_ptrs) {
      wr32(scratch + at, scratch + to);
    }
    for (auto& [arg, to] : c.arg_ptrs) {
      c.args[arg] = scratch + to;
    }
    wr32(args, c.function);
    for (int i = 0; i < 4; i++) {
      wr32(args + 4 + 4 * i, c.args[i]);
    }
    g_after = std::move(c.after);
    g_after_scratch = scratch;
    return 1;
  }
  return 0;
}

// ---- "hardware" --------------------------------------------------------------------------------

u64 dev9_present() {
  // Internet play needs Sony's servers: only LAN sees a network adapter
  return intern_from_c(-1, 0, "*game-mode*")->value() == intern_from_c(-1, 0, "lan").offset;
}

u64 start_hw() {
  wireless::stop();  // the player has not chosen yet
  init_sockets();
  lg::info("[lan] network address {}", ip_string(local_ip()));
  return 0;
}

u64 poll_is_started(s32 config) {
  if (config < 0) {
    return 2;  // ready to choose a connection
  }
  if (config == kWirelessConfig) {
    return wireless::start() ? 0 : (u64)(s64)-1;
  }
  wireless::stop();
  return 0;
}

u64 shutdown_hw() {
  close_session();
  wireless::stop();
  return 0;
}

u64 poll_is_shutdown() {
  return 0;
}

u64 get_config_list() {
  constexpr u32 kSize = 48 + 10 * 200;  // eznet-combination-list
  if (!g_config_list) {
    g_config_list = kmalloc(kglobalheap, kSize, KMALLOC_MEMSET, "eznet-list").offset;
  }
  if (!ee_ok(g_config_list, kSize)) {
    return 0;
  }
  memset(ee<u8>(g_config_list), 0, kSize);
  wr32(g_config_list + 0, wireless::available() ? kWirelessConfig : 1);  // length
  wr32(g_config_list + 4, 1);  // default, from 1
  const u32 entry = g_config_list + 48;
  const u32 ip = local_ip();
  strcpy(ee<char>(entry + 8), "LAN");
  strcpy(ee<char>(entry + 72), "LAN");
  strcpy(ee<char>(entry + 136), ip ? ip_string(ip).c_str() : "---");
  if (wireless::available()) {
    const u32 second = entry + 200;
    strcpy(ee<char>(second + 8), "Local Wireless");
    strcpy(ee<char>(second + 72), "Local Wireless");
    strcpy(ee<char>(second + 136), "no router");
  }
  return g_config_list;
}

u64 get_mac(u32 out) {
  init_sockets();
  if (ee_ok(out, 6)) {
    memcpy(ee<u8>(out), &g_instance, 6);
  }
  return 0;
}

// ---- the game's own UDP packets ----------------------------------------------------------------

u64 udp_open(s32 port) {
  init_sockets();
  if (g_race_fd >= 0) {
    close_socket(g_race_fd);
  }
  g_race_in.clear();
  g_race_fd = open_udp((u16)port);
  return (u64)(s64)(g_race_fd >= 0 ? g_race_fd + 1 : -1);  // the game wants > 0
}

u64 udp_close(s32 sock) {
  if (g_race_fd >= 0 && sock == g_race_fd + 1) {
    close_socket(g_race_fd);
    g_race_fd = -1;
    g_race_in.clear();
  }
  return 0;
}

u64 udp_sendto(s32 sock, u32 data, s32 len, u32 ip, s32 port) {
  if (g_race_fd < 0 || sock != g_race_fd + 1 || len <= 0 || len > (s32)sizeof(g_io_buf) ||
      !ee_ok(data, len)) {
    return (u64)(s64)-1;
  }
  memcpy(g_io_buf, ee<u8>(data), len);
  sockaddr_in a = make_addr(ip, (u16)port);
  const int n = (int)sendto(g_race_fd, reinterpret_cast<const char*>(g_io_buf), len, 0, (sockaddr*)&a, sizeof(a));
  // a full buffer is just a lost packet
  return (u64)(s64)(n < 0 && would_block() ? len : n);
}

u64 udp_recvfrom(s32 sock, u32 data, s32 max_len, u32 ip_out, u32 port_out) {
  if (g_race_fd < 0 || sock != g_race_fd + 1 || max_len <= 0 || !ee_ok(data, max_len)) {
    return (u64)(s64)-1;
  }
  for (int k = 0; k < 128; k++) {
    u8* const buf = g_io_buf;
    sockaddr_in a{};
    socklen_t len = sizeof(a);
    const int n = (int)recvfrom(g_race_fd, reinterpret_cast<char*>(buf), sizeof(g_io_buf), 0,
                                (sockaddr*)&a, &len);
    if (n < 0) {
      break;
    }
    if (n > 0 && n <= max_len) {
      g_race_in.push_back({ntohl(a.sin_addr.s_addr), ntohs(a.sin_port), {buf, buf + n}});
    }
  }
  // The game reads one packet per frame. After a hitch the rest would stay late for the whole
  // race, so skip the oldest race data (121); lost packets are normal to the game.
  constexpr size_t kMaxWaiting = 8;
  for (auto it = g_race_in.begin(); g_race_in.size() > kMaxWaiting && it != g_race_in.end();) {
    it = it->data[0] == 121 ? g_race_in.erase(it) : it + 1;
  }
  if (g_race_in.empty()) {
    return (u64)(s64)-1;
  }
  const UdpPacket p = std::move(g_race_in.front());
  g_race_in.pop_front();
  memcpy(ee<u8>(data), p.data.data(), p.data.size());
  wr32(ip_out, p.ip);
  wr32(port_out, p.port);
  return p.data.size();
}

}  // namespace lan
}  // namespace jakx

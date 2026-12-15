#include "usc.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <mstcpip.h>
#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif
#else
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#endif

namespace usc {

// ------------------------------------------------------------------ clock
uint64_t nowNs() {
#ifdef _WIN32
  static LARGE_INTEGER freq = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return f; }();
  LARGE_INTEGER c;
  QueryPerformanceCounter(&c);
  uint64_t q = (uint64_t)c.QuadPart, f = (uint64_t)freq.QuadPart;
  return (q / f) * 1000000000ull + (q % f) * 1000000000ull / f;
#else
  timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
#endif
}

void sleepMs(int ms) {
  std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

int64_t HeardClock::update(int64_t frame, int64_t estLocalNs) {
  double off = (double)frame * 1e9 / rate_;
  double a = (double)estLocalNs - off;
  if (!have_ || std::fabs(a - anchor_) > 8e6) { anchor_ = a; have_ = true; }
  else anchor_ += (a - anchor_) * 0.005;
  return (int64_t)(anchor_ + off);
}

// ------------------------------------------------------------------ wire helpers
namespace {
struct W {
  std::vector<uint8_t> b;
  void u8(uint8_t v) { b.push_back(v); }
  void u16(uint16_t v) { for (int i = 0; i < 2; i++) b.push_back((uint8_t)(v >> (8 * i))); }
  void u32(uint32_t v) { for (int i = 0; i < 4; i++) b.push_back((uint8_t)(v >> (8 * i))); }
  void u64(uint64_t v) { for (int i = 0; i < 8; i++) b.push_back((uint8_t)(v >> (8 * i))); }
  void str(const std::string& s) { size_t n = std::min<size_t>(60, s.size()); u8((uint8_t)n); b.insert(b.end(), s.begin(), s.begin() + n); }
};
struct R {
  const uint8_t* p; size_t n, i = 0;
  R(const uint8_t* p, size_t n) : p(p), n(n) {}
  uint8_t u8() { return i < n ? p[i++] : (i++, 0); }
  uint16_t u16() { uint16_t v = 0; for (int k = 0; k < 2; k++) v |= (uint16_t)u8() << (8 * k); return v; }
  uint32_t u32() { uint32_t v = 0; for (int k = 0; k < 4; k++) v |= (uint32_t)u8() << (8 * k); return v; }
  uint64_t u64() { uint64_t v = 0; for (int k = 0; k < 8; k++) v |= (uint64_t)u8() << (8 * k); return v; }
  std::string str() { size_t len = u8(); size_t e = std::min(n, i + len); std::string s = i < e ? std::string((const char*)p + i, e - i) : ""; i = e; return s; }
};
std::vector<uint8_t> head(uint8_t type) { W w; w.u32(kMagic); w.u8(type); return w.b; }
uint32_t us(double ms) { return ms <= 0 ? 0 : (uint32_t)(ms * 1000); }
}  // namespace

bool parseLink(const std::string& text, std::string& addr, std::string& pin, std::string& name) {
  const std::string pre = "usc://";
  if (text.size() < pre.size() || text.compare(0, pre.size(), pre) != 0) return false;
  std::string rest = text.substr(pre.size());
  std::string query;
  size_t q = rest.find('?');
  if (q != std::string::npos) { query = rest.substr(q + 1); rest = rest.substr(0, q); }
  while (!rest.empty() && rest.back() == '/') rest.pop_back();
  addr = rest;
  size_t pos = 0;
  while (pos <= query.size()) {
    size_t amp = query.find('&', pos);
    std::string kv = query.substr(pos, amp == std::string::npos ? std::string::npos : amp - pos);
    size_t eq = kv.find('=');
    if (eq != std::string::npos) {
      std::string k = kv.substr(0, eq), v = kv.substr(eq + 1);
      std::string dec;
      for (size_t i = 0; i < v.size(); i++) {
        if (v[i] == '%' && i + 2 < v.size()) { dec += (char)strtol(v.substr(i + 1, 2).c_str(), nullptr, 16); i += 2; }
        else if (v[i] == '+') dec += ' ';
        else dec += v[i];
      }
      if (k == "pin") pin = dec;
      if (k == "name") name = dec;
    }
    if (amp == std::string::npos) break;
    pos = amp + 1;
  }
  return !addr.empty();
}

std::string deviceId(const std::string& stored) {
  if (!stored.empty()) return stored;
  char b[16];
  uint64_t t = nowNs() ^ ((uint64_t)(uintptr_t)&b << 20);
  snprintf(b, sizeof b, "%08x", (unsigned)((t * 2654435761u) >> 8));
  return b;
}

// ------------------------------------------------------------------ Endpoint / Udp
std::string Endpoint::str() const {
  char buf[40];
  snprintf(buf, sizeof buf, "%u.%u.%u.%u", ip >> 24, (ip >> 16) & 255, (ip >> 8) & 255, ip & 255);
  return buf;
}

bool Endpoint::parse(const std::string& text, uint16_t defPort, Endpoint& out) {
  std::string host = text;
  uint16_t port = defPort;
  size_t c = host.rfind(':');
  if (c != std::string::npos && host.find(':') == c) {
    port = (uint16_t)atoi(host.c_str() + c + 1);
    host = host.substr(0, c);
  }
  while (!host.empty() && host.back() == ' ') host.pop_back();
  while (!host.empty() && host.front() == ' ') host.erase(host.begin());
  if (host.empty()) return false;
  in_addr a{};
  if (inet_pton(AF_INET, host.c_str(), &a) == 1) { out.ip = ntohl(a.s_addr); out.port = port; return true; }
  addrinfo hints{}, *res = nullptr;  // a name like "Tanmays-MacBook.local"
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_DGRAM;
  if (getaddrinfo(host.c_str(), nullptr, &hints, &res) == 0 && res) {
    out.ip = ntohl(((sockaddr_in*)res->ai_addr)->sin_addr.s_addr);
    out.port = port;
    freeaddrinfo(res);
    return true;
  }
  return false;
}

Udp::Udp() {
#ifdef _WIN32
  static bool once = [] { WSADATA d; return WSAStartup(MAKEWORD(2, 2), &d) == 0; }();
  (void)once;
#endif
}
Udp::~Udp() { close(); }

bool Udp::open(uint16_t bindPort, std::string& err) {
  close();
#ifdef _WIN32
  SOCKET s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (s == INVALID_SOCKET) { err = "Can't open a network socket."; return false; }
  DWORD tv = 250;
  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tv, sizeof tv);
  BOOL no = FALSE; DWORD ret = 0;
  WSAIoctl(s, SIO_UDP_CONNRESET, &no, sizeof no, nullptr, 0, &ret, nullptr, nullptr);  // ignore ICMP "port closed"
#else
  int s = ::socket(AF_INET, SOCK_DGRAM, 0);
  if (s < 0) { err = "Can't open a network socket."; return false; }
  timeval tv{0, 250000};
  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
#endif
  int one = 1;
  setsockopt(s, SOL_SOCKET, SO_BROADCAST, (const char*)&one, sizeof one);
  int buf = 1 << 20;
  setsockopt(s, SOL_SOCKET, SO_RCVBUF, (const char*)&buf, sizeof buf);
  int tos = 0xB8;  // DSCP EF: ask the router to treat audio as urgent (ignored where unsupported)
  setsockopt(s, IPPROTO_IP, IP_TOS, (const char*)&tos, sizeof tos);
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_ANY);
  a.sin_port = htons(bindPort);
  if (::bind(s, (sockaddr*)&a, sizeof a) != 0) {
    err = "Port " + std::to_string(bindPort) + " is busy.";
#ifdef _WIN32
    closesocket(s);
#else
    ::close(s);
#endif
    return false;
  }
  s_ = (intptr_t)s;
  return true;
}

void Udp::close() {
  if (s_ == -1) return;
#ifdef _WIN32
  closesocket((SOCKET)s_);
#else
  ::close((int)s_);
#endif
  s_ = -1;
}

void Udp::send(const uint8_t* d, size_t len, const Endpoint& to) {
  if (s_ == -1) return;
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(to.ip);
  a.sin_port = htons(to.port);
  sendto((decltype(::socket(0, 0, 0)))s_, (const char*)d, (int)len, 0, (sockaddr*)&a, sizeof a);
}

int Udp::recv(uint8_t* buf, size_t cap, Endpoint& from) {
  if (s_ == -1) return -1;
  sockaddr_in a{};
  socklen_t l = sizeof a;
  int n = (int)recvfrom((decltype(::socket(0, 0, 0)))s_, (char*)buf, (int)cap, 0, (sockaddr*)&a, &l);
  if (n < 0) return -1;
  from.ip = ntohl(a.sin_addr.s_addr);
  from.port = ntohs(a.sin_port);
  return n;
}

std::vector<uint32_t> broadcastAddresses() {
  std::vector<uint32_t> out{0xFFFFFFFFu};
#ifdef _WIN32
  ULONG size = 0;
  GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr, nullptr, &size);
  std::vector<uint8_t> mem(size);
  auto* list = (IP_ADAPTER_ADDRESSES*)mem.data();
  if (GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr, list, &size) == NO_ERROR) {
    for (auto* a = list; a; a = a->Next) {
      if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
      for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
        if (u->Address.lpSockaddr->sa_family != AF_INET) continue;
        uint32_t ip = ntohl(((sockaddr_in*)u->Address.lpSockaddr)->sin_addr.s_addr);
        int prefix = u->OnLinkPrefixLength;
        uint32_t mask = prefix == 0 ? 0 : 0xFFFFFFFFu << (32 - prefix);
        out.push_back(ip | ~mask);
      }
    }
  }
#else
  ifaddrs* ifs = nullptr;
  if (getifaddrs(&ifs) == 0) {
    for (auto* i = ifs; i; i = i->ifa_next) {
      if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || !(i->ifa_flags & IFF_UP) || (i->ifa_flags & IFF_LOOPBACK)) continue;
      if (!i->ifa_netmask) continue;
      uint32_t ip = ntohl(((sockaddr_in*)i->ifa_addr)->sin_addr.s_addr);
      uint32_t mask = ntohl(((sockaddr_in*)i->ifa_netmask)->sin_addr.s_addr);
      out.push_back(ip | ~mask);
    }
    freeifaddrs(ifs);
  }
#endif
  std::sort(out.begin(), out.end());
  out.erase(std::unique(out.begin(), out.end()), out.end());
  return out;
}

std::vector<uint32_t> localAddresses() {
  std::vector<uint32_t> out{0x7F000001u};
#ifdef _WIN32
  ULONG size = 0;
  GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr, nullptr, &size);
  std::vector<uint8_t> mem(size);
  auto* list = (IP_ADAPTER_ADDRESSES*)mem.data();
  if (GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr, list, &size) == NO_ERROR)
    for (auto* a = list; a; a = a->Next)
      for (auto* u = a->FirstUnicastAddress; u; u = u->Next)
        if (u->Address.lpSockaddr->sa_family == AF_INET) out.push_back(ntohl(((sockaddr_in*)u->Address.lpSockaddr)->sin_addr.s_addr));
#else
  ifaddrs* ifs = nullptr;
  if (getifaddrs(&ifs) == 0) {
    for (auto* i = ifs; i; i = i->ifa_next)
      if (i->ifa_addr && i->ifa_addr->sa_family == AF_INET) out.push_back(ntohl(((sockaddr_in*)i->ifa_addr)->sin_addr.s_addr));
    freeifaddrs(ifs);
  }
#endif
  std::sort(out.begin(), out.end());
  out.erase(std::unique(out.begin(), out.end()), out.end());
  return out;
}

std::vector<Found> discover(int waitMs, uint16_t port) {
  Udp u;
  std::string err;
  if (!u.open(0, err)) return {};
  auto pkt = head(kDiscover);
  auto targets = broadcastAddresses();
  auto mine = localAddresses();
  std::map<std::string, Found> byName;
  uint64_t start = nowNs(), lastSend = 0;
  uint8_t buf[512];
  while ((nowNs() - start) / 1000000 < (uint64_t)waitMs) {
    if (nowNs() - lastSend > 300000000ull) {  // ask again every 300 ms (UDP can drop)
      for (uint32_t t : targets) u.send(pkt.data(), pkt.size(), Endpoint{t, port});
      lastSend = nowNs();
    }
    Endpoint from;
    int n = u.recv(buf, sizeof buf, from);
    if (n < 5) continue;
    R r(buf, (size_t)n);
    if (r.u32() != kMagic || r.u8() != kAnnounce) continue;
    std::string name = r.str();
    uint16_t p = r.u16();
    bool needs = r.u8() != 0;
    if (std::binary_search(mine.begin(), mine.end(), from.ip)) continue;   // our own host answering: not a device to join
    Endpoint e{from.ip, p ? p : port};
    auto& f = byName[name];
    f.name = name; f.needsPin = needs;
    if (std::find(f.endpoints.begin(), f.endpoints.end(), e) == f.endpoints.end()) f.endpoints.push_back(e);
  }
  std::vector<Found> out;
  for (auto& kv : byName) out.push_back(kv.second);
  return out;
}

// ------------------------------------------------------------------ Receiver
Receiver::Receiver(double trimMs, int slip) : slipThreshold_(slip) {
  trimNs_ = (int64_t)(trimMs * 1e6);
  ringL_ = new float[kCap]();
  ringR_ = new float[kCap]();
}
Receiver::~Receiver() { delete[] ringL_; delete[] ringR_; }

void Receiver::setOffset(int64_t ns) { Guard g(lock_); offsetNs_ = ns; offsetValid_ = true; }
int64_t Receiver::offsetNow() { Guard g(lock_); return offsetNs_; }
void Receiver::setOutputLatencyNs(int64_t ns) { Guard g(lock_); latencyNs_ = ns; }
double Receiver::outputLatencyMs() { Guard g(lock_); return latencyNs_ / 1e6; }
double Receiver::trimMs() { Guard g(lock_); return trimNs_ / 1e6; }
void Receiver::setTrim(double ms) { Guard g(lock_); trimNs_ = (int64_t)(ms * 1e6); }
void Receiver::setControl(int volume, bool mute, int channel, int extraMs) {
  Guard g(lock_);
  gainTarget_ = mute ? 0.f : std::max(0, std::min(100, volume)) / 100.f;
  channel_ = channel;
  extraNs_ = (int64_t)extraMs * 1000000;
}
double Receiver::addTrim(double ms) { Guard g(lock_); trimNs_ += (int64_t)(ms * 1e6); return trimNs_ / 1e6; }
double Receiver::leadMs() { Guard g(lock_); return std::max(leadCur_, leadPrev_) / 1e6; }

void Receiver::remember(int64_t pos) { recent_[recentHead_] = pos; recentHead_ = (recentHead_ + 1) % kRecent; if (recentN_ < kRecent) recentN_++; }
int64_t Receiver::findRecent(int64_t pos) {
  for (int i = 0; i < recentN_; i++) if (std::llabs(recent_[i] - pos) <= 2) return recent_[i];
  return INT64_MIN;
}

// Writes `frames` samples at ring position `pos`. is24: three bytes per channel, otherwise two. Lock held.
void Receiver::place(int64_t pos, int frames, const uint8_t* d, bool is24) {
  for (int i = 0; i < frames; i++) {
    float l, rr;
    if (is24) {
      const uint8_t* q = d + i * 6;
      int32_t a = (int32_t)((uint32_t)q[0] << 8 | (uint32_t)q[1] << 16 | (uint32_t)q[2] << 24) >> 8;
      int32_t b = (int32_t)((uint32_t)q[3] << 8 | (uint32_t)q[4] << 16 | (uint32_t)q[5] << 24) >> 8;
      l = a / 8388608.f; rr = b / 8388608.f;
    } else {
      int16_t a, b; memcpy(&a, d + i * 4, 2); memcpy(&b, d + i * 4 + 2, 2);   // little endian on both platforms
      l = a / 32768.f; rr = b / 32768.f;
    }
    int idx = (int)((pos + i) & kMask);
    ringL_[idx] = l; ringR_[idx] = rr;
  }
}

void Receiver::ingest(const uint8_t* b, int len) {
  if (len < kAudioHeader) return;
  R r(b, (size_t)len);
  r.u32(); r.u8();
  bool is24 = (r.u8() & 1) != 0;
  int frames = r.u16();
  uint32_t s = r.u32();
  uint64_t playTime = r.u64();
  int bpf = is24 ? 6 : 4;
  if (frames <= 0 || len < kAudioHeader + frames * bpf) return;
  Guard g(lock_);
  if (!hasSession_ || s != session_) {
    hasSession_ = true; session_ = s; tRef_ = (int64_t)playTime; writeEnd_ = 0; readPos_ = 0; locked_ = false;
    recentN_ = 0; recentHead_ = 0; ramp_.valid = false;
    std::fill(ringL_, ringL_ + kCap, 0.f);
    std::fill(ringR_, ringR_ + kCap, 0.f);
  }
  packets_++;
  int64_t pos = (int64_t)std::llround((double)((int64_t)playTime - tRef_) * 48000.0 / 1e9);
  if (std::llabs(pos - writeEnd_) <= 2) pos = writeEnd_;
  if (pos < 0 || pos < writeEnd_ - kCap / 2) return;
  if (locked_ && pos + frames < (int64_t)readPos_) { late_++; return; }
  bool concealed = false;
  if (pos > writeEnd_) {                                   // a packet (or more) never came
    int64_t gapStart = writeEnd_, gap = pos - writeEnd_;
    if (writeEnd_ > 0) lost_ += std::max<int64_t>(1, gap / frames);
    if (conceal_ && gapStart > 0 && gap <= 2400 && gapStart - gap >= 0) {   // (needs `gap` samples of history)
      // Repeat the sound just before the hole, fading to silence, instead of a hard cut (which clicks).
      for (int64_t i = 0; i < gap; i++) {
        float gain = 1.f - (float)(i + 1) / (float)gap;
        int64_t src = gapStart - 1 - i;     // the sound just before the hole, played backwards: no jump at the start
        ringL_[(gapStart + i) & kMask] = ringL_[src & kMask] * gain;
        ringR_[(gapStart + i) & kMask] = ringR_[src & kMask] * gain;
      }
      concealed = true;
    } else {
      for (int64_t g2 = std::max<int64_t>(gapStart, pos - kCap); g2 < pos; g2++) { ringL_[g2 & kMask] = 0; ringR_[g2 & kMask] = 0; }
    }
  }
  place(pos, frames, b + kAudioHeader, is24);
  if (concealed) {                                         // fade the new sound in, so the join does not click
    int n = std::min(kRamp, frames);
    ramp_.valid = true; ramp_.pos = pos; ramp_.n = n;
    for (int i = 0; i < n; i++) {
      int idx = (int)((pos + i) & kMask);
      ramp_.l[i] = ringL_[idx]; ramp_.r[i] = ringR_[idx];
      float f = (float)(i + 1) / (float)n;
      ringL_[idx] *= f; ringR_[idx] *= f;
    }
  }
  remember(pos);
  writeEnd_ = std::max<int64_t>(writeEnd_, pos + frames);
}

// One repair packet per group of four: if exactly one of the four is missing, rebuild it from the parity and the other three.
void Receiver::ingestParity(const uint8_t* b, int len) {
  if (len < kAudioHeader + 1) return;
  R r(b, (size_t)len);
  r.u32(); r.u8();
  bool is24 = (r.u8() & 1) != 0;
  int frames = r.u16();
  uint32_t s = r.u32();
  uint64_t firstPlay = r.u64();
  int K = r.u8();
  int bpf = is24 ? 6 : 4;
  size_t plen = (size_t)frames * bpf;
  if (frames <= 0 || K < 2 || K > 8 || len < (int)(kAudioHeader + 1 + plen)) return;
  const uint8_t* par = b + kAudioHeader + 1;
  Guard g(lock_);
  if (!hasSession_ || s != session_) return;
  int64_t pos[8]; int missing = -1, nMissing = 0;
  for (int k = 0; k < K; k++) {
    double t = (double)((int64_t)firstPlay - tRef_) + (double)k * frames * 1e9 / 48000.0;
    int64_t want = (int64_t)std::llround(t * 48000.0 / 1e9);
    int64_t have = findRecent(want);
    if (have == INT64_MIN) { nMissing++; missing = k; pos[k] = want; } else pos[k] = have;
  }
  if (nMissing != 1) return;
  int64_t mp = pos[missing];
  if (mp < 0 || mp < writeEnd_ - kCap / 2) return;
  if (locked_ && mp + frames < (int64_t)readPos_) return;   // too late to be worth rebuilding
  std::vector<uint8_t> rec(par, par + plen);
  for (int k = 0; k < K; k++) {
    if (k == missing) continue;
    for (int i = 0; i < frames; i++) {
      int idx = (int)((pos[k] + i) & kMask);
      float vl = ringL_[idx], vr = ringR_[idx];
      if (ramp_.valid && pos[k] + i >= ramp_.pos && pos[k] + i < ramp_.pos + ramp_.n) { vl = ramp_.l[pos[k] + i - ramp_.pos]; vr = ramp_.r[pos[k] + i - ramp_.pos]; }   // undo the fade-in
      if (is24) {
        int32_t a = (int32_t)std::lrintf(vl * 8388608.f), c2 = (int32_t)std::lrintf(vr * 8388608.f);
        rec[i * 6 + 0] ^= (uint8_t)(a & 0xFF); rec[i * 6 + 1] ^= (uint8_t)((a >> 8) & 0xFF); rec[i * 6 + 2] ^= (uint8_t)((a >> 16) & 0xFF);
        rec[i * 6 + 3] ^= (uint8_t)(c2 & 0xFF); rec[i * 6 + 4] ^= (uint8_t)((c2 >> 8) & 0xFF); rec[i * 6 + 5] ^= (uint8_t)((c2 >> 16) & 0xFF);
      } else {
        int16_t a = (int16_t)std::max(-32768.f, std::min(32767.f, std::nearbyint(vl * 32768.f)));
        int16_t c2 = (int16_t)std::max(-32768.f, std::min(32767.f, std::nearbyint(vr * 32768.f)));
        rec[i * 4 + 0] ^= (uint8_t)(a & 0xFF); rec[i * 4 + 1] ^= (uint8_t)(((uint16_t)a) >> 8);
        rec[i * 4 + 2] ^= (uint8_t)(c2 & 0xFF); rec[i * 4 + 3] ^= (uint8_t)(((uint16_t)c2) >> 8);
      }
    }
  }
  bool gapWasCounted = mp + frames <= writeEnd_;
  place(mp, frames, rec.data(), is24);
  if (ramp_.valid && ramp_.pos == mp + frames) {            // the sound after it had been faded in; put it back
    for (int i = 0; i < ramp_.n; i++) { int idx = (int)((ramp_.pos + i) & kMask); ringL_[idx] = ramp_.l[i]; ringR_[idx] = ramp_.r[i]; }
    ramp_.valid = false;
  }
  remember(mp);
  writeEnd_ = std::max<int64_t>(writeEnd_, mp + frames);
  if (gapWasCounted && lost_ > 0) lost_--;
  repaired_++;
}

void Receiver::render(float* out, int n, int64_t heardLocalNs, int rate) {
  Guard g(lock_);
  int64_t now = (int64_t)nowNs();
  heardLocalNs += extraNs_;   // a Bluetooth speaker is heard later than the device reports
  int64_t lead = heardLocalNs - trimNs_ - now;
  leadCur_ = std::max(leadCur_, lead);
  if (now - leadRoll_ > 3000000000ll) { leadPrev_ = leadCur_; leadCur_ = 0; leadRoll_ = now; }
  if (!hasSession_ || !offsetValid_) { memset(out, 0, sizeof(float) * 2 * n); return; }

  int64_t heardHost = heardLocalNs - trimNs_ + offsetNs_;   // + trim = this speaker plays later
  int64_t desired = (int64_t)std::llround((double)(heardHost - tRef_) * 48000.0 / 1e9);
  if (!locked_) { readPos_ = (double)desired; locked_ = true; }
  double err = (double)desired - readPos_;
  if (std::fabs(err) > 960) { readPos_ = (double)desired; jumps_++; }
  // Drift: never skip samples (that clicks and crackles). Play a hair faster or slower, at most 0.2%, and let the
  // error shrink smoothly. Small errors inside the dead band are left alone.
  double trim = 1.0;
  if (std::fabs(err) >= std::max(slipThreshold_, 8)) { trim = 1.0 + std::max(-0.002, std::min(0.002, err / 48000.0)); slips_++; }

  const double step = 48000.0 / rate * trim;
  const int64_t lo = writeEnd_ - kCap;
  auto at = [&](int64_t p, float* l, float* r) {
    if (p >= 0 && p < writeEnd_ && p >= lo) { *l = ringL_[p & kMask]; *r = ringR_[p & kMask]; }
    else { *l = 0; *r = 0; }
  };
  float pk = 0;
  for (int i = 0; i < n; i++) {
    double p = readPos_ + i * step;
    int64_t p0 = (int64_t)std::floor(p);
    float l0, r0, l1 = 0, r1 = 0;
    at(p0, &l0, &r0);
    float L = l0, Rr = r0;
    if (rate != 48000 || trim != 1.0) {
      at(p0 + 1, &l1, &r1);
      float f = (float)(p - (double)p0);
      L = l0 + (l1 - l0) * f;
      Rr = r0 + (r1 - r0) * f;
    }
    out[2 * i] = L;
    out[2 * i + 1] = Rr;
    pk = std::max(pk, std::max(std::fabs(L), std::fabs(Rr)));
  }
  readPos_ += n * step;
  if (channel_ != 0) {
    for (int i = 0; i < n; i++) {
      float a = out[2 * i], b = out[2 * i + 1];
      float v = channel_ == 1 ? a : channel_ == 2 ? b : (a + b) * 0.5f;
      out[2 * i] = v; out[2 * i + 1] = v;
    }
  }
  float g0 = gainCur_, g1 = gainTarget_;
  pk = 0;
  for (int i = 0; i < n; i++) {
    float g = g0 + (g1 - g0) * (float)(i + 1) / (float)n;
    out[2 * i] *= g; out[2 * i + 1] *= g;
    pk = std::max(pk, std::max(std::fabs(out[2 * i]), std::fabs(out[2 * i + 1])));
  }
  gainCur_ = g1;
  peak_ = std::max<double>(pk, peak_ * 0.98);
}

// ------------------------------------------------------------------ Listener
Listener::Listener(std::vector<Endpoint> candidates, double trimMs, std::string myName, std::string pin, std::string id)
    : rx(trimMs), name_(std::move(myName)), pin_(std::move(pin)), id_(deviceId(id)) {
  std::vector<Endpoint> uniq;
  for (auto& c : candidates) if (std::find(uniq.begin(), uniq.end(), c) == uniq.end()) uniq.push_back(c);
  cand_ = uniq;
  if (!cand_.empty()) host_ = cand_[0];
  locked_ = cand_.size() == 1;
  if (locked_) link_ = host_.isLinkLocal() ? "Cable" : "Wi-Fi / LAN";
}
Listener::~Listener() { stop(); }

bool Listener::start(std::string& err) {
  if (cand_.empty()) { err = "No host address."; return false; }
  if (!sock_.open(0, err)) return false;
  running_ = true;
  tRecv_ = std::thread([this] { recvLoop(); });
  tTick_ = std::thread([this] { tickLoop(); });
  return true;
}

void Listener::stop() {
  if (!running_.exchange(false)) return;
  if (tRecv_.joinable()) tRecv_.join();
  if (tTick_.joinable()) tTick_.join();
  sock_.close();
}

ListenerStats Listener::stats() {
  std::lock_guard<std::mutex> g(m_);
  ListenerStats s;
  int64_t best = 0;
  if (!samples_.empty()) { best = samples_[0].delay; for (auto& x : samples_) best = std::min(best, x.delay); }
  uint64_t now = nowNs();
  s.connected = lastPacket_ != 0 && now - lastPacket_ < 1000000000ull;
  s.reachable = gotReply_;
  s.denied = denied_;
  s.link = locked_ ? link_ : "";
  s.offsetMs = rx.offsetNow() / 1e6;
  s.rttMs = best / 1e6;
  s.latencyMs = rx.outputLatencyMs();
  s.packets = rx.packets(); s.slips = rx.slips(); s.relocks = rx.jumps(); s.late = rx.late(); s.lost = rx.lost(); s.repaired = rx.repaired(); s.nowPlaying = nowPlaying_;
  s.health = s.connected ? health_ : 0;
  s.switches = switches_;
  s.volume = ctlVol_; s.mute = ctlMute_; s.channel = ctlCh_; s.extraMs = ctlExtra_;
  return s;
}

void Listener::updateHealth() {
  std::lock_guard<std::mutex> g(m_);
  int total = rx.lost() + rx.late() + rx.jumps() * 3;
  history_.push_back(total);
  if (history_.size() > 10) history_.erase(history_.begin());
  health_ = std::max(0, 100 - (total - history_.front()) * 4);
}

// Move to the other link if this one went silent, or the other is clearly faster (a cable was plugged in).
void Listener::considerSwitch() {
  std::lock_guard<std::mutex> g(m_);
  uint64_t now = nowNs();
  int64_t curBest = INT64_MAX;
  for (auto& x : samples_) curBest = std::min(curBest, x.delay);
  bool silent = lastHostSync_ != 0 && now - lastHostSync_ > 2000000000ull;
  const Endpoint* bestE = nullptr; int64_t bestD = INT64_MAX;
  for (auto& kv : alt_) {
    if (kv.second.last == 0 || now - kv.second.last > 2500000000ull || kv.second.s.empty()) continue;
    int64_t m = INT64_MAX;
    for (auto& s : kv.second.s) m = std::min(m, s.delay);
    if (m < bestD) { bestD = m; bestE = &kv.first; }
  }
  if (!bestE) { betterStreak_ = 0; return; }
  bool better = bestD < curBest * 6 / 10 && curBest - bestD > 300000;
  betterStreak_ = better ? betterStreak_ + 1 : 0;
  if (!silent && betterStreak_ < 3) return;
  Endpoint e = *bestE, old = host_;
  samples_ = alt_[e].s;
  alt_[old] = Alt{};
  alt_.erase(e);
  host_ = e;
  link_ = host_.isLinkLocal() ? "Cable" : "Wi-Fi / LAN";
  lastHostSync_ = now; betterStreak_ = 0; switches_++;
  W w; w.u32(kMagic); w.u8(kHello); w.str(pin_); w.str(id_); w.str(name_); w.u8(kCaps);
  sock_.send(w.b.data(), w.b.size(), e);
}

void Listener::tickLoop() {
  int tick = 0;
  while (running_) {
    std::vector<Endpoint> targets, others;
    bool isLocked;
    double rmin = 0, rmax = 0;
    Endpoint host;
    std::string link;
    {
      std::lock_guard<std::mutex> g(m_);
      isLocked = locked_;
      targets = locked_ ? std::vector<Endpoint>{host_} : cand_;
      for (auto& c : cand_) if (!(c == host_)) others.push_back(c);
      host = host_; link = link_;
      if (!samples_.empty()) {
        int64_t lo = samples_[0].delay, hi = lo;
        for (auto& x : samples_) { lo = std::min(lo, x.delay); hi = std::max(hi, x.delay); }
        rmin = lo / 1e6; rmax = hi / 1e6;
      }
    }
    for (auto& t : targets) {
      if (tick % 5 == 0) { W w; w.u32(kMagic); w.u8(kHello); w.str(pin_); w.str(id_); w.str(name_); w.u8(kCaps); sock_.send(w.b.data(), w.b.size(), t); }
      if (tick < 60 || tick % 5 == 0) {   // clock sync: 10/s for 6 s, then 2/s
        W w; w.u32(kMagic); w.u8(kSyncReq); w.u64(nowNs());
        sock_.send(w.b.data(), w.b.size(), t);
      }
    }
    if (isLocked && tick % 20 == 3) for (auto& o : others) { W w; w.u32(kMagic); w.u8(kSyncReq); w.u64(nowNs()); sock_.send(w.b.data(), w.b.size(), o); }
    if (isLocked && tick % 20 == 13) considerSwitch();
    if (isLocked && tick % 10 == 5) {   // report our timing to the host once a second
      updateHealth();
      int h;
      { std::lock_guard<std::mutex> g(m_); h = health_; }
      W w; w.u32(kMagic); w.u8(kStatus);
      w.u32(us(rmin)); w.u32(us(rmax)); w.u32(us(rx.outputLatencyMs()));
      w.u32((uint32_t)rx.lost()); w.u32((uint32_t)rx.late());
      w.u32((uint32_t)(int32_t)(rx.trimMs() * 1000));
      w.str(link); w.str(name_); w.u32(us(rx.leadMs())); w.str(id_); w.u8((uint8_t)h);
      sock_.send(w.b.data(), w.b.size(), host);
    }
    tick++;
    sleepMs(100);
  }
}

void Listener::addSample(int64_t delay, int64_t offset) {  // m_ held
  samples_.push_back({delay, offset});
  if (samples_.size() > 16) samples_.erase(samples_.begin());
  syncCount_++;
  Sample best = samples_[0];
  for (auto& s : samples_) if (s.delay < best.delay) best = s;
  if (!haveOffset_ || syncCount_ < 40) { rx.setOffset(best.offset); haveOffset_ = true; }
  else {   // after warm-up glide by at most 50 us per update so audio never jumps
    int64_t cur = rx.offsetNow();
    rx.setOffset(cur + std::max<int64_t>(-50000, std::min<int64_t>(50000, best.offset - cur)));
  }
}

void Listener::recvLoop() {
  std::vector<uint8_t> buf(4096);
  while (running_) {
    Endpoint from;
    int n = sock_.recv(buf.data(), buf.size(), from);
    if (n < 5) continue;
    uint64_t t4 = nowNs();
    R r(buf.data(), (size_t)n);
    if (r.u32() != kMagic) continue;
    uint8_t type = r.u8();
    bool fromHost;
    { std::lock_guard<std::mutex> g(m_); fromHost = locked_ && from == host_; }
    if (type == kAudio && fromHost) {
      { std::lock_guard<std::mutex> g(m_); lastPacket_ = t4; denied_ = false; }
      bits_ = (n > 5 && (buf[5] & 1)) ? 24 : 16;
      rx.ingest(buf.data(), n);
    } else if (type == kParity && fromHost) {
      rx.ingestParity(buf.data(), n);
    } else if (type == kMeta && fromHost) {
      int len = r.u16(); std::string t;
      for (int i = 0; i < len && r.i < r.n; i++) t.push_back((char)r.u8());
      std::lock_guard<std::mutex> g(m_); nowPlaying_ = t;
    } else if (type == kTrim && fromHost) {
      int32_t d = (int32_t)r.u32();
      double now = rx.addTrim(d / 1000.0);
      if (onTrim) onTrim(now);
    } else if (type == kControl && fromHost) {
      int vol = r.u8(); bool mute = r.u8() != 0; int ch = r.u8(); bool setTrim = r.u8() != 0;
      int32_t trimUs = (int32_t)r.u32(); int extra = r.u16();
      rx.setControl(vol, mute, ch, extra);
      { std::lock_guard<std::mutex> g(m_); ctlVol_ = vol; ctlMute_ = mute; ctlCh_ = ch; ctlExtra_ = extra; }
      if (setTrim) { rx.setTrim(trimUs / 1000.0); if (onTrim) onTrim(trimUs / 1000.0); }
    } else if (type == kDenied) {
      std::lock_guard<std::mutex> g(m_); denied_ = true;
    } else if (type == kSyncResp) {
      int64_t t1 = (int64_t)r.u64(), t2 = (int64_t)r.u64(), t3 = (int64_t)r.u64(), t4i = (int64_t)t4;
      int64_t delay = (t4i - t1) - (t3 - t2);
      int64_t offset = ((t2 - t1) + (t3 - t4i)) / 2;   // host = local + offset
      std::lock_guard<std::mutex> g(m_);
      gotReply_ = true;
      if (!locked_) {
        pending_[from].push_back({delay, offset});
        if (firstReply_ == 0) firstReply_ = t4;
        if (t4 - firstReply_ > 500000000ull) {          // after 0.5 s keep the fastest path (a cable beats Wi-Fi)
          const Endpoint* bestE = nullptr; int64_t bestD = INT64_MAX;
          for (auto& kv : pending_) {
            int64_t m = INT64_MAX;
            for (auto& s : kv.second) m = std::min(m, s.delay);
            if (m < bestD) { bestD = m; bestE = &kv.first; }
          }
          if (bestE) {
            host_ = *bestE; locked_ = true; lastHostSync_ = t4;
            link_ = host_.isLinkLocal() ? "Cable" : "Wi-Fi / LAN";
            auto v = pending_[host_];
            for (auto& kv : pending_) if (!(kv.first == host_)) { Alt a; a.s = kv.second; a.last = t4; alt_[kv.first] = a; }
            pending_.clear();
            for (auto& s : v) addSample(s.delay, s.offset);
          }
        }
      } else if (from == host_) { lastHostSync_ = t4; addSample(delay, offset); }
      else {
        Alt& a = alt_[from];
        a.s.push_back({delay, offset}); a.last = t4;
        if (a.s.size() > 6) a.s.erase(a.s.begin());
      }
    }
  }
}

// ------------------------------------------------------------------ Host (the sending side)
Host::Host(std::string name, uint16_t port) : name_(std::move(name)), port_(port) {
  session_ = (uint32_t)(nowNs() | 1);
}
Host::~Host() { stop(); }

bool Host::start(std::string& err) {
  if (!sock_.open(port_, err)) return false;
  running_ = true;
  tRecv_ = std::thread([this] { recvLoop(); });
  tTick_ = std::thread([this] { tickLoop(); });
  return true;
}
void Host::stop() {
  if (!running_.exchange(false)) return;
  if (tRecv_.joinable()) tRecv_.join();
  if (tTick_.joinable()) tTick_.join();
  sock_.close();
}
void Host::setPin(const std::string& p) { std::lock_guard<std::mutex> g(m_); pin_ = p; }
std::string Host::pin() { std::lock_guard<std::mutex> g(m_); return pin_; }

void Host::sendControl(const Endpoint& e, const DeviceSettings& s) {
  W w; w.u32(kMagic); w.u8(kControl);
  int vol = std::max(0, std::min(100, s.volume * master_ / 100));
  w.u8((uint8_t)vol); w.u8((s.mute || muteAll_) ? 1 : 0); w.u8((uint8_t)s.channel); w.u8(1);
  w.u32((uint32_t)(int32_t)(s.trimMs * 1000)); w.u16((uint16_t)std::max(0, std::min(2000, s.extraMs)));
  sock_.send(w.b.data(), w.b.size(), e);
}

void Host::setMaster(int v, bool mute) {
  std::vector<std::pair<Endpoint, DeviceSettings>> items;
  {
    std::lock_guard<std::mutex> g(m_);
    master_ = std::max(0, std::min(100, v)); muteAll_ = mute;
    for (auto& kv : peers_) if (kv.second.authed) items.push_back({kv.first, settings_[kv.second.id]});
  }
  for (auto& it : items) { std::lock_guard<std::mutex> g(m_); sendControl(it.first, it.second); }
}

void Host::edit(const std::string& id, const std::function<void(DeviceSettings&)>& f) {
  std::lock_guard<std::mutex> g(m_);
  DeviceSettings& s = settings_[id];
  f(s);
  dirty_ = true;
  for (auto& kv : peers_) if (kv.second.id == id && kv.second.authed) sendControl(kv.first, s);
}

int Host::count() {
  std::lock_guard<std::mutex> g(m_);
  uint64_t now = nowNs(); int n = 0;
  for (auto& kv : peers_) if (kv.second.authed && now - kv.second.seen < 1500000000ull) n++;
  return n;
}

std::vector<Peer> Host::peers() {
  std::lock_guard<std::mutex> g(m_);
  std::vector<Peer> out;
  uint64_t now = nowNs();
  for (auto& kv : peers_) {
    if (!kv.second.authed || now - kv.second.seen > 1500000000ull || kv.second.id.empty()) continue;
    Peer p; p.id = kv.second.id; p.st = kv.second.st; p.hasStatus = kv.second.hasSt;
    p.s = settings_[p.id]; p.address = kv.first.str();
    out.push_back(p);
  }
  return out;
}

std::string Host::saveSettings() {
  std::lock_guard<std::mutex> g(m_);
  std::string out;
  char buf[64];
  for (auto& kv : settings_) {
    const DeviceSettings& s = kv.second;
    std::string nm = s.name;
    for (auto& ch : nm) if (ch == '\t' || ch == '\n') ch = ' ';
    snprintf(buf, sizeof buf, "\t%d\t%d\t%d\t%.2f\t%d\t%d\n", s.volume, s.mute ? 1 : 0, s.channel, s.trimMs, s.extraMs, s.zone);
    out += kv.first + "\t" + nm + buf;
  }
  return out;
}

void Host::loadSettings(const std::string& text) {
  std::lock_guard<std::mutex> g(m_);
  size_t pos = 0;
  while (pos < text.size()) {
    size_t e = text.find('\n', pos);
    std::string line = text.substr(pos, e == std::string::npos ? std::string::npos : e - pos);
    pos = e == std::string::npos ? text.size() : e + 1;
    std::vector<std::string> f;
    size_t p = 0;
    while (true) { size_t t = line.find('\t', p); f.push_back(line.substr(p, t == std::string::npos ? std::string::npos : t - p)); if (t == std::string::npos) break; p = t + 1; }
    if (f.size() < 8) continue;
    DeviceSettings s;
    s.name = f[1]; s.volume = atoi(f[2].c_str()); s.mute = atoi(f[3].c_str()) != 0; s.channel = atoi(f[4].c_str());
    s.trimMs = atof(f[5].c_str()); s.extraMs = atoi(f[6].c_str()); s.zone = atoi(f[7].c_str());
    settings_[f[0]] = s;
  }
}

void Host::recvLoop() {
  std::vector<uint8_t> buf(2048);
  while (running_) {
    Endpoint from;
    int n = sock_.recv(buf.data(), buf.size(), from);
    if (n < 5) continue;
    uint64_t t2 = nowNs();
    R r(buf.data(), (size_t)n);
    if (r.u32() != kMagic) continue;
    uint8_t type = r.u8();
    if (type == kDiscover) {
      W w; w.u32(kMagic); w.u8(kAnnounce); w.str(name_); w.u16(port_);
      { std::lock_guard<std::mutex> g(m_); w.u8(pin_.empty() ? 0 : 1); }
      sock_.send(w.b.data(), w.b.size(), from);
    } else if (type == kSyncReq) {
      uint64_t t1 = r.u64();
      { std::lock_guard<std::mutex> g(m_);
        auto it = peers_.find(from);
        if (!pin_.empty() && (it == peers_.end() || !it->second.authed)) continue;
        P& p = peers_[from]; p.seen = t2; if (pin_.empty()) p.authed = true; }
      W w; w.u32(kMagic); w.u8(kSyncResp); w.u64(t1); w.u64(t2); w.u64(nowNs());
      sock_.send(w.b.data(), w.b.size(), from);
    } else if (type == kHello) {
      std::string given = r.str(), id = r.str(), nm = r.str();
      uint8_t caps = r.u8();   // absent from older speakers: they get plain 16-bit
      std::lock_guard<std::mutex> g(m_);
      if (!pin_.empty() && given != pin_) { auto h = head(kDenied); sock_.send(h.data(), h.size(), from); continue; }
      P& p = peers_[from];
      bool isNew = !p.authed || p.id != id;
      p.seen = nowNs(); p.authed = true; p.id = id; p.caps = caps;
      if (isNew) {
        p.pushedAt = p.seen;
        if (!id.empty()) { DeviceSettings& s = settings_[id]; if (!nm.empty() && s.name != nm) { s.name = nm; dirty_ = true; } sendControl(from, s); }
        if (!nowPlaying_.empty()) sendMeta(from);
      }
    } else if (type == kStatus) {
      Status s;
      s.rttMinMs = r.u32() / 1000.0; s.rttMaxMs = r.u32() / 1000.0; s.latencyMs = r.u32() / 1000.0;
      s.lost = (int)r.u32(); s.late = (int)r.u32(); s.trimMs = (int32_t)r.u32() / 1000.0;
      s.link = r.str(); s.name = r.str(); s.leadMs = r.u32() / 1000.0; s.deviceId = r.str(); s.health = r.u8();
      std::lock_guard<std::mutex> g(m_);
      auto it = peers_.find(from);
      if (it == peers_.end() || (!it->second.authed && !pin_.empty())) continue;
      P& p = it->second;
      p.authed = true; p.seen = nowNs(); p.st = s; p.hasSt = true;
      if (p.id.empty()) p.id = s.deviceId;
      if (!p.id.empty() && p.seen - p.pushedAt > 2500000000ull) {   // a nudge made on the speaker itself is remembered too
        DeviceSettings& ds = settings_[p.id];
        if (std::fabs(ds.trimMs - s.trimMs) > 0.05) { ds.trimMs = s.trimMs; dirty_ = true; }
      }
    }
  }
}

bool Host::zoneAccepts(int zone, int source) {   // m_ held
  if (source < 0 || zone < 0 || zone >= 3) return true;
  switch (zoneSrc_[zone]) {
    case 1: return source == 0;
    case 2: return source == 1;
    default: return source == (songsActive_ ? 0 : 1);
  }
}

void Host::sendMeta(const Endpoint& e) {   // m_ held
  W w; w.u32(kMagic); w.u8(kMeta);
  size_t n = std::min<size_t>(200, nowPlaying_.size());
  w.u16((uint16_t)n); w.b.insert(w.b.end(), nowPlaying_.begin(), nowPlaying_.begin() + n);
  sock_.send(w.b.data(), w.b.size(), e);
}
void Host::setNowPlaying(const std::string& text) {
  std::lock_guard<std::mutex> g(m_);
  if (text == nowPlaying_) return;
  nowPlaying_ = text;
  uint64_t now = nowNs();
  for (auto& kv : peers_) if (kv.second.authed && now - kv.second.seen < 5000000000ull) sendMeta(kv.first);
}

// Audio must be sent far enough ahead for the slowest speaker: its own lead + half the network round trip + jitter.
// With "automatic delay" on, the delay also grows a little whenever any speaker reports late or lost audio, and
// shrinks again after half a minute of clean playback.
void Host::tickLoop() {
  int tick = 0;
  while (running_) {
    double need = 0;
    bool any = false;
    {
      std::lock_guard<std::mutex> g(m_);
      uint64_t now = nowNs();
      int bad = 0;
      for (auto& kv : peers_) {
        if (!kv.second.authed || now - kv.second.seen > 1500000000ull || !kv.second.hasSt) continue;
        any = true;
        const Status& s = kv.second.st;
        double lead = s.leadMs > 0 ? s.leadMs : 60;
        need = std::max(need, lead + s.rttMaxMs / 2 + 2 * (s.rttMaxMs - s.rttMinMs));
        bad += s.lost + s.late;
      }
      if (adaptive_ && any) {
        if (bad > lastBad_) { adaptBoost_ = std::min(150.0, adaptBoost_ + 10); cleanTicks_ = 0; }
        else if (adaptBoost_ > 0 && ++cleanTicks_ >= 120) { adaptBoost_ = std::max(0.0, adaptBoost_ - 5); cleanTicks_ = 0; }
      }
      lastBad_ = bad;
      if (tick % 8 == 0 && !nowPlaying_.empty())
        for (auto& kv : peers_) if (kv.second.authed && now - kv.second.seen < 5000000000ull) sendMeta(kv.first);
    }
    if (!any) need = 60;
    double target = std::min(500.0, std::max(20.0, std::round(need + margin_ + (adaptive_ ? adaptBoost_ : 0))));
    // Steady delay: grow at once when needed, shrink only after ten seconds of being clearly lower. Every jump of
    // more than 10 ms moves the whole timeline and costs a click, so the fewer the better.
    if (curMs_ <= 0) curMs_ = target;
    else if (target > curMs_ + 6) { curMs_ = target; lowTicks_ = 0; }
    else if (target < curMs_ - 12) { if (++lowTicks_ >= 40) { curMs_ = target; lowTicks_ = 0; } }
    else lowTicks_ = 0;
    bufferNs_ = (uint64_t)(curMs_ * 1e6);
    tick++;
    sleepMs(250);
  }
}

// Cuts a live stream into packets with exact play times, and sends them to every authorised speaker in a zone that
// wants this source. 16-bit packets hold 5 ms, 24-bit ones 4 ms (to stay under the network packet limit).
void Host::pushAudio(const float* st, int frames, uint64_t heardHostNs, int source) {
  if (!running_) return;
  std::lock_guard<std::mutex> pg(pushM_);
  if (pl_.empty()) {
    int64_t drift = (int64_t)(heardHostNs + bufferNs_) - (int64_t)expectedNext_;
    uint64_t want = heardHostNs + bufferNs_;
    startTime_ = (expectedNext_ != 0 && std::llabs(drift) < 10000000) ? expectedNext_ : want;
  }
  for (int i = 0; i < frames; i++) { pl_.push_back(st[2 * i]); pr_.push_back(st[2 * i + 1]); }
  bool b24, rep;
  std::vector<Endpoint> targets;
  {
    std::lock_guard<std::mutex> g(m_);
    uint64_t now = nowNs();
    bool all24 = true, any2 = false;
    for (auto& kv : peers_) {
      if (!kv.second.authed || now - kv.second.seen >= 5000000000ull) continue;
      if (!(kv.second.caps & 1)) all24 = false;      // one speaker that cannot play 24-bit: everyone gets 16-bit
      if (kv.second.caps & 2) any2 = true;
      if (zoneAccepts(settings_[kv.second.id].zone, source)) targets.push_back(kv.first);
    }
    b24 = bit24_ && all24; rep = repair_ && any2;
    eff24_ = b24;
  }
  const int n = b24 ? 192 : 240, bpf = b24 ? 6 : 4;
  size_t off = 0;
  while (pl_.size() - off >= (size_t)n) {
    W w;
    w.b.reserve(kAudioHeader + n * bpf);
    w.u32(kMagic); w.u8(kAudio); w.u8(b24 ? 1 : 0); w.u16((uint16_t)n); w.u32(session_); w.u64(startTime_);
    for (int i = 0; i < n; i++) {
      for (float v : {pl_[off + i], pr_[off + i]}) {
        float c = std::max(-1.f, std::min(1.f, v));
        if (b24) {
          int32_t s = (int32_t)std::lrintf(c * 8388607.f);
          w.b.push_back((uint8_t)(s & 0xFF)); w.b.push_back((uint8_t)((s >> 8) & 0xFF)); w.b.push_back((uint8_t)((s >> 16) & 0xFF));
        } else {
          int16_t s = (int16_t)(c * 32767);
          w.b.push_back((uint8_t)(s & 0xFF)); w.b.push_back((uint8_t)((uint16_t)s >> 8));
        }
      }
    }
    for (auto& t : targets) sock_.send(w.b.data(), w.b.size(), t);
    if (rep) {   // every fourth packet is followed by a repair packet: the XOR of the four
      size_t plen = (size_t)n * bpf;
      if (parCount_ > 0 && (startTime_ != parNext_ || n != parFrames_ || source != parSource_ || b24 != parB24_)) parCount_ = 0;
      if (parCount_ == 0) { parBuf_.assign(plen, 0); parFirst_ = startTime_; parFrames_ = n; parSource_ = source; parB24_ = b24; }
      for (size_t i = 0; i < plen; i++) parBuf_[i] ^= w.b[kAudioHeader + i];
      parCount_++;
      parNext_ = startTime_ + (uint64_t)n * 1000000000ull / 48000;
      if (parCount_ == 4) {
        W p; p.u32(kMagic); p.u8(kParity); p.u8(b24 ? 1 : 0); p.u16((uint16_t)n); p.u32(session_); p.u64(parFirst_); p.u8(4);
        p.b.insert(p.b.end(), parBuf_.begin(), parBuf_.end());
        for (auto& t : targets) sock_.send(p.b.data(), p.b.size(), t);
        parCount_ = 0;
      }
    } else parCount_ = 0;
    startTime_ += (uint64_t)n * 1000000000ull / 48000;
    off += n;
  }
  if (off) { pl_.erase(pl_.begin(), pl_.begin() + off); pr_.erase(pr_.begin(), pr_.begin() + off); }
  expectedNext_ = startTime_ + (uint64_t)pl_.size() * 1000000000ull / 48000;
}

}  // namespace usc

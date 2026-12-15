// Universal SyncCast core — shared by the Windows and Android listeners (and testable on a Mac).
// Same wire format as the Mac app. See mac/Sources/usynccast/Protocol.swift.
//
//   audio    : magic u32 | type u8=1 | flags u8 | frames u16 | session u32 | playTimeNs u64 | int16 stereo interleaved
//   syncReq  : magic u32 | type u8=2 | t1 u64
//   syncResp : magic u32 | type u8=3 | t1 u64 | t2 u64 | t3 u64
//   hello    : magic u32 | type u8=4 | pin str | deviceId str | name str | caps u8 (optional: bit0 24-bit audio, bit1 repair packets, bit2 now-playing)
//   trim     : magic u32 | type u8=5 | deltaMicros i32
//   status   : magic u32 | type u8=6 | rttMinUs rttMaxUs latencyUs lost late (u32) | trimUs i32 | link str | name str | leadUs u32 | deviceId str | health u8
//   discover : magic u32 | type u8=7                 (broadcast by a listener looking for hosts)
//   announce : magic u32 | type u8=8 | name str | port u16 | needsPin u8   (host's answer)
//   control  : magic u32 | type u8=9 | volume u8 | mute u8 | channel u8 | setTrim u8 | trimUs i32 | extraMs u16   (host -> one listener)
//   denied   : magic u32 | type u8=10                (host -> listener: wrong code)
//   parity   : magic u32 | type u8=11 | flags u8 | frames u16 | session u32 | firstPlayNs u64 | count u8 | xor of `count` payloads
//   meta     : magic u32 | type u8=12 | len u16 | utf8 "now playing" text        (host -> listener)
// audio flags: bit0 = 24-bit samples (3 bytes per channel) instead of 16-bit.
// playTimeNs = the host-clock instant the first sample of the packet must be HEARD.
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace usc {

constexpr uint32_t kMagic = 0x434E5953;  // "SYNC"
constexpr uint8_t kCaps = 7;   // what this build can receive: 24-bit, repair packets, now-playing
enum : uint8_t { kAudio = 1, kSyncReq = 2, kSyncResp = 3, kHello = 4, kTrim = 5, kStatus = 6, kDiscover = 7, kAnnounce = 8, kControl = 9, kDenied = 10, kParity = 11, kMeta = 12 };
constexpr int kRate = 48000;
constexpr int kAudioHeader = 20;
constexpr uint16_t kDefaultPort = 5810;

uint64_t nowNs();  // monotonic clock, nanoseconds (QueryPerformanceCounter / CLOCK_MONOTONIC)
void sleepMs(int ms);

// ---- tiny spin lock (audio thread must never block on a kernel mutex) ----
class SpinLock {
 public:
  void lock() { while (f_.test_and_set(std::memory_order_acquire)) {} }
  void unlock() { f_.clear(std::memory_order_release); }
 private:
  std::atomic_flag f_ = ATOMIC_FLAG_INIT;
};
struct Guard {
  explicit Guard(SpinLock& l) : l_(l) { l_.lock(); }
  ~Guard() { l_.unlock(); }
  SpinLock& l_;
};

// ---- networking (IPv4 UDP) ----
struct Endpoint {
  uint32_t ip = 0;     // host byte order
  uint16_t port = 0;
  bool operator==(const Endpoint& o) const { return ip == o.ip && port == o.port; }
  bool operator<(const Endpoint& o) const { return ip != o.ip ? ip < o.ip : port < o.port; }
  std::string str() const;
  bool isLinkLocal() const { return (ip >> 16) == 0xA9FE; }  // 169.254.x.x = a plain cable between two computers
  static bool parse(const std::string& text, uint16_t defaultPort, Endpoint& out);  // "192.168.1.5" or "192.168.1.5:5810"
};

class Udp {
 public:
  Udp();
  ~Udp();
  bool open(uint16_t bindPort, std::string& err);  // bindPort 0 = any
  void close();
  void send(const uint8_t* data, size_t len, const Endpoint& to);
  int recv(uint8_t* buf, size_t cap, Endpoint& from);  // blocks up to ~250 ms; returns -1 on timeout
 private:
  intptr_t s_ = -1;
};

std::vector<uint32_t> broadcastAddresses();  // 255.255.255.255 plus each adapter's subnet broadcast

struct Found {
  std::string name;
  std::vector<Endpoint> endpoints;  // every address that answered (Wi-Fi and cable)
  bool needsPin = false;
};
// "usc://192.168.0.10:5810?pin=1234&name=Mac" -> address text, pin, name. Returns false if it is not such a link.
bool parseLink(const std::string& text, std::string& addr, std::string& pin, std::string& name);
std::string deviceId(const std::string& storedId);  // returns storedId, or a fresh random 8-hex id if empty
std::vector<Found> discover(int waitMs = 1200, uint16_t port = kDefaultPort);   // other devices only: this device's own host is left out
/// Every IPv4 address of this device (and 127.0.0.1), host byte order. Used to avoid joining ourselves.
std::vector<uint32_t> localAddresses();

// ---- the receiving speaker ----
struct Status {
  std::string name, link, deviceId;
  double rttMinMs = 0, rttMaxMs = 0, latencyMs = 0, trimMs = 0, leadMs = 0;
  int lost = 0, late = 0, health = 100;
};

// What a host remembers about one speaker.
struct DeviceSettings {
  std::string name;
  int zone = 0, volume = 100, channel = 0, extraMs = 0;  // channel: 0 stereo, 1 left, 2 right, 3 mono
  bool mute = false;
  double trimMs = 0;
};

// Smooths the noisy "when will this buffer be heard" estimate that Windows/Android give us into a
// steady line, so the receiver does not correct for timestamp jitter. heard(frame) = anchor + frame/rate.
class HeardClock {
 public:
  explicit HeardClock(int rate) : rate_(rate) {}
  // frame = index of the first frame of the buffer we are about to deliver; estLocalNs = our best guess when it is heard.
  int64_t update(int64_t frame, int64_t estLocalNs);
 private:
  int rate_;
  double anchor_ = 0;
  bool have_ = false;
};

class Receiver {
 public:
  explicit Receiver(double trimMs, int slipThresholdSamples = 4);
  ~Receiver();
  void ingest(const uint8_t* pkt, int len);
  void ingestParity(const uint8_t* pkt, int len);   // rebuilds one lost packet of a group of four
  void setConceal(bool on) { Guard g(lock_); conceal_ = on; }
  int repaired() const { return repaired_; }
  // Fill `n` interleaved stereo float frames at `rate` Hz. heardLocalNs = when the first frame is heard (local clock).
  void render(float* out, int n, int64_t heardLocalNs, int rate);

  void setOffset(int64_t ns);  // hostTime = localTime + offset
  int64_t offsetNow();
  void setOutputLatencyNs(int64_t ns);
  double outputLatencyMs();
  double trimMs();
  double addTrim(double ms);
  void setTrim(double ms);
  void setControl(int volume, bool mute, int channel, int extraMs);  // sent by the host
  double leadMs();
  int packets() const { return packets_; }
  int slips() const { return slips_; }
  int jumps() const { return jumps_; }
  int late() const { return late_; }
  int lost() const { return lost_; }
  double peak() const { return peak_; }  // recent output level 0..1 (for a "sound is playing" meter)

 private:
  static constexpr int kCap = 1 << 18, kMask = kCap - 1;
  float *ringL_, *ringR_;
  SpinLock lock_;
  bool hasSession_ = false, locked_ = false, offsetValid_ = false;
  uint32_t session_ = 0;
  int64_t tRef_ = 0, writeEnd_ = 0, offsetNs_ = 0, trimNs_ = 0, latencyNs_ = 0;
  double readPos_ = 0;
  int64_t leadCur_ = 0, leadPrev_ = 0, leadRoll_ = 0;
  int slipThreshold_;
  int packets_ = 0, slips_ = 0, jumps_ = 0, late_ = 0, lost_ = 0;
  double peak_ = 0;
  bool conceal_ = true;
  int repaired_ = 0;
  static constexpr int kRecent = 64, kRamp = 32;
  int64_t recent_[kRecent]; int recentN_ = 0, recentHead_ = 0;
  struct Ramp { bool valid = false; int64_t pos = 0; int n = 0; float l[kRamp], r[kRamp]; } ramp_;
  void remember(int64_t pos);
  int64_t findRecent(int64_t pos);
  void place(int64_t pos, int frames, const uint8_t* d, bool is24);
  int64_t extraNs_ = 0;
  float gainTarget_ = 1, gainCur_ = 1;
  int channel_ = 0;
};

struct ListenerStats {
  bool connected = false, reachable = false, denied = false;
  std::string link;
  double offsetMs = 0, rttMs = 0, latencyMs = 0;
  int packets = 0, slips = 0, relocks = 0, late = 0, lost = 0;
  int health = 100, switches = 0;
  int volume = 100, channel = 0, extraMs = 0;
  bool mute = false;
  int repaired = 0;
  std::string nowPlaying;
};

// Finds the host's clock, then keeps the receiver in sync. Probes every candidate address and keeps the fastest.
class Listener {
 public:
  Listener(std::vector<Endpoint> candidates, double trimMs, std::string myName, std::string pin = "", std::string deviceId = "");
  ~Listener();
  bool start(std::string& err);
  void stop();
  ListenerStats stats();
  int bits() const { return bits_; }   // sample size arriving from the host: 16 or 24 (0 = none yet)
  Receiver rx;
  std::function<void(double)> onTrim;  // the host moved our speaker (ms, absolute trim now)

 private:
  void recvLoop();
  void tickLoop();
  void addSample(int64_t delay, int64_t offset);
  void considerSwitch();
  void updateHealth();
  struct Sample { int64_t delay, offset; };
  struct Alt { std::vector<Sample> s; uint64_t last = 0; };
  std::map<Endpoint, Alt> alt_;
  std::vector<int> history_;
  int health_ = 100, switches_ = 0, betterStreak_ = 0;
  uint64_t lastHostSync_ = 0;
  bool denied_ = false;
  int ctlVol_ = 100, ctlCh_ = 0, ctlExtra_ = 0;
  bool ctlMute_ = false;
  std::string pin_, id_, nowPlaying_;
  std::atomic<int> bits_{0};
  Udp sock_;
  std::atomic<bool> running_{false};
  std::thread tRecv_, tTick_;
  std::mutex m_;
  Endpoint host_;
  std::vector<Endpoint> cand_;
  bool locked_ = false, haveOffset_ = false, gotReply_ = false;
  std::string link_, name_;
  std::map<Endpoint, std::vector<Sample>> pending_;
  uint64_t firstReply_ = 0, lastPacket_ = 0;
  std::vector<Sample> samples_;
  int syncCount_ = 0;
};

// ---- the sending side (Windows / Android as host) ----
struct Peer {
  std::string id;
  Status st;
  bool hasStatus = false;
  DeviceSettings s;
  std::string address;
};

class Host {
 public:
  explicit Host(std::string name, uint16_t port = kDefaultPort);
  ~Host();
  bool start(std::string& err);
  void stop();
  void setPin(const std::string& pin);
  std::string pin();
  void setMaster(int volume, bool mute);
  // Interleaved float stereo, 48 kHz. heardHostNs = when the FIRST frame will be heard on the host's own speaker.
  // source: 0 = songs, 1 = live (phone sound, line-in). Zones decide which speakers get which source.
  void pushAudio(const float* stereo, int frames, uint64_t heardHostNs, int source = 1);
  // Audio quality options (all off by default): 24-bit samples, one repair packet per four, auto delay.
  /// True while 24-bit is really in use (asked for, and every connected speaker can play it).
  bool active24() const { return eff24_; }
  void setQuality(bool bit24, bool repair, bool adaptive) { std::lock_guard<std::mutex> g(m_); bit24_ = bit24; repair_ = repair; adaptive_ = adaptive; if (!adaptive) adaptBoost_ = 0; }
  void setZoneSource(int zone, int source) { std::lock_guard<std::mutex> g(m_); if (zone >= 0 && zone < 3) zoneSrc_[zone] = source; }   // 0 auto, 1 songs, 2 live
  int zoneSource(int zone) { std::lock_guard<std::mutex> g(m_); return zone >= 0 && zone < 3 ? zoneSrc_[zone] : 0; }
  void setSongsActive(bool on) { songsActive_ = on; }
  void setNowPlaying(const std::string& text);
  double adaptBoostMs() { return adaptBoost_; }
  void setNet(int marginMs) { margin_ = marginMs; }
  double bufferMs() { return bufferNs_ / 1e6; }
  std::vector<Peer> peers();
  void edit(const std::string& id, const std::function<void(DeviceSettings&)>& f);
  std::string saveSettings();
  void loadSettings(const std::string& text);
  bool takeDirty() { return dirty_.exchange(false); }
  const std::string& name() const { return name_; }
  int count();

 private:
  struct P { uint64_t seen = 0, pushedAt = 0; uint8_t caps = 0; bool authed = false; std::string id; Status st; bool hasSt = false; };
  void recvLoop();
  void tickLoop();
  void sendControl(const Endpoint& e, const DeviceSettings& s);
  std::string name_;
  uint16_t port_;
  Udp sock_;
  std::atomic<bool> running_{false}, dirty_{false};
  std::thread tRecv_, tTick_;
  std::mutex m_;
  std::map<Endpoint, P> peers_;
  std::map<std::string, DeviceSettings> settings_;
  std::string pin_;
  int master_ = 100, margin_ = 25;
  bool muteAll_ = false;
  uint32_t session_ = 0;
  std::atomic<uint64_t> bufferNs_{80000000};
  bool bit24_ = false, repair_ = false, adaptive_ = false;
  std::atomic<bool> eff24_{false};
  int zoneSrc_[3] = {0, 0, 0};
  std::atomic<bool> songsActive_{false};
  std::string nowPlaying_;
  double adaptBoost_ = 0, curMs_ = 0; int lastBad_ = 0, cleanTicks_ = 0, lowTicks_ = 0;
  std::vector<uint8_t> parBuf_; int parCount_ = 0, parFrames_ = 0, parSource_ = -9; bool parB24_ = false; uint64_t parFirst_ = 0, parNext_ = 0;
  bool zoneAccepts(int zone, int source);
  void sendMeta(const Endpoint& e);
  std::mutex pushM_;
  std::vector<float> pl_, pr_;
  uint64_t startTime_ = 0, expectedNext_ = 0;
};

}  // namespace usc

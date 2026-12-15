// Loopback self-test of the C++ host + listener: code check, per-device control, saved settings, health.
#include "usc.h"
#include <cmath>
#include <cstdio>
using namespace usc;
static int fails = 0;
#define CHECK(c, msg) do { bool ok_ = (c); printf("  %s  %s\n", ok_ ? "ok  " : "FAIL", msg); if (!ok_) fails++; } while (0)

int main() {
  Host host("selftest", 5811);
  host.setPin("1234");
  std::string err;
  if (!host.start(err)) { puts(err.c_str()); return 2; }
  std::atomic<bool> pushing{true};
  std::thread pusher([&] {   // a live 440 Hz tone, pushed in 10 ms chunks at real time
    int64_t n = 0; uint64_t next = nowNs();
    std::vector<float> buf(480 * 2);
    while (pushing) {
      for (int i = 0; i < 480; i++) { float v = 0.5f * sinf(2 * 3.14159265f * 440 * (float)(n + i) / 48000.f); buf[2 * i] = v; buf[2 * i + 1] = v; }
      host.pushAudio(buf.data(), 480, nowNs() + 10000000);
      n += 480; next += 10000000;
      while (nowNs() < next) sleepMs(1);
    }
  });

  Endpoint e{0x7F000001, 5811};
  // 1. wrong code is refused
  Listener bad({e}, 0, "intruder", "0000", "bad00001");
  bad.start(err);
  // 2. right code joins
  Listener good({e}, 0, "speaker-a", "1234", "good0001");
  good.start(err);
  good.rx.setOutputLatencyNs(12000000);
  HeardClock hc(48000);
  int64_t frame = 0; uint64_t t0 = nowNs(); int64_t next = (int64_t)nowNs();
  std::vector<float> out(256);
  double peakFull = 0, peakHalf = 0, peakLeftOnly = 0, rightWhenLeft = 0;
  bool volSet = false, chSet = false;
  while ((nowNs() - t0) < 14000000000ull) {
    double secs = (nowNs() - t0) / 1e9;
    int64_t est = (int64_t)nowNs() + 12000000 + 2 * 128 * 1000000000ll / 48000;
    good.rx.render(out.data(), 128, hc.update(frame, est), 48000);
    double pk = 0, pkR = 0;
    for (int i = 0; i < 128; i++) { pk = std::max<double>(pk, fabs(out[2 * i])); pkR = std::max<double>(pkR, fabs(out[2 * i + 1])); }
    if (secs > 6 && secs < 7) peakFull = std::max(peakFull, pk);
    if (secs > 6 && !volSet) { host.edit("good0001", [](DeviceSettings& s) { s.volume = 50; s.trimMs = 4; }); volSet = true; }
    if (secs > 9 && secs < 10) peakHalf = std::max(peakHalf, pk);
    if (secs > 10 && !chSet) { host.edit("good0001", [](DeviceSettings& s) { s.volume = 100; s.channel = 1; }); chSet = true; }
    frame += 128; next += 128ll * 1000000000ll / 48000;
    while ((int64_t)nowNs() < next) std::this_thread::sleep_for(std::chrono::microseconds(200));
    if (secs > 12 && secs < 13) { peakLeftOnly = std::max(peakLeftOnly, pk); rightWhenLeft = std::max(rightWhenLeft, pkR); }
  }
  auto sg = good.stats(); auto sb = bad.stats();
  auto peers = host.peers();
  printf("good: lost=%d late=%d relocks=%d slips=%d\n", sg.lost, sg.late, sg.relocks, sg.slips);
  printf("good: connected=%d health=%d vol=%d ch=%d trim=%.1f | bad: denied=%d connected=%d | peers=%zu\n",
         sg.connected, sg.health, sg.volume, sg.channel, good.rx.trimMs(), sb.denied, sb.connected, peers.size());
  printf("peaks: full=%.3f half=%.3f left=%.3f right-while-left=%.3f buffer=%.0fms\n", peakFull, peakHalf, peakLeftOnly, rightWhenLeft, host.bufferMs());
  CHECK(sg.connected, "right code: audio arrives");
  CHECK(sb.denied && !sb.connected, "wrong code: refused");
  CHECK(peers.size() == 1, "host lists only the authorised speaker");
  CHECK(peakFull > 0.3, "tone is audible at volume 100");
  CHECK(peakHalf > 0.2 && peakHalf < peakFull * 0.65, "volume 50 halves the level");
  CHECK(sg.volume == 100 && sg.channel == 1, "control reached the speaker");
  CHECK(fabs(good.rx.trimMs() - 4.0) < 0.2, "saved offset was applied on the speaker");
  CHECK(sg.health >= 90, "sync health high on a clean link");
  std::string saved = host.saveSettings();
  CHECK(saved.find("good0001") != std::string::npos, "settings are saved for the device id");
  Host h2("t2", 5812); h2.loadSettings(saved);
  CHECK(h2.saveSettings() == saved, "settings reload identically");
  std::string a, p, n;
  CHECK(parseLink("usc://192.168.0.5:5810?pin=4321&name=My%20Mac", a, p, n) && a == "192.168.0.5:5810" && p == "4321" && n == "My Mac", "QR link parses");
  pushing = false; pusher.join(); good.stop(); bad.stop(); host.stop();
  printf(fails ? "SELFTEST FAILED\n" : "SELFTEST PASSED\n");
  return fails ? 1 : 0;
}

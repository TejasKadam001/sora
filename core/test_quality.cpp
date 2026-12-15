// Loss test: a host and a listener talk through a proxy that drops every 11th audio packet.
// Measures clicks (big sample jumps) in a pure tone with the quality options on and off.
#include "usc.h"
#include <cmath>
#include <cstdio>
using namespace usc;
static int fails = 0;
#define CHECK(c, msg) do { bool ok_ = (c); printf("  %s  %s\n", ok_ ? "ok  " : "FAIL", msg); if (!ok_) fails++; } while (0)

struct Result { int clicks = 0, repaired = 0, lost = 0, late = 0; double peak = 0; std::string np; double buf = 0; };

static bool EXT = false;
static Result run(uint16_t hostPort, uint16_t proxyPort, bool dropOn, bool b24, bool repair, bool conceal, bool adaptive, double secs = 9) {
  Host host("qt", EXT ? 5899 : hostPort);
  std::string err;
  host.setQuality(b24, repair, adaptive);
  host.setNowPlaying("Test Song - Artist");
  if (!EXT && !host.start(err)) { puts(err.c_str()); exit(2); }
  Udp front, back;
  front.open(proxyPort, err); back.open(0, err);
  std::atomic<bool> run{true};
  Endpoint client, hostEp{0x7F000001, (uint16_t)(EXT ? 5810 : hostPort)};
  std::atomic<bool> haveClient{false};
  std::atomic<int> audioSeen{0};
  std::thread up([&] { std::vector<uint8_t> b(4096); while (run) { Endpoint f; int n = front.recv(b.data(), b.size(), f); if (n > 0) { client = f; haveClient = true; back.send(b.data(), n, hostEp); } } });
  std::thread down([&] {
    std::vector<uint8_t> b(4096);
    while (run) {
      Endpoint f; int n = back.recv(b.data(), b.size(), f);
      if (n <= 0 || !haveClient) continue;
      if (n > 5 && b[4] == kAudio) { int k = ++audioSeen; if (dropOn && k % 11 == 0) continue; }
      front.send(b.data(), n, client);
    }
  });
  std::atomic<bool> pushing{true};
  std::thread pusher([&] {
    int64_t n = 0; uint64_t next = nowNs(); std::vector<float> buf(480 * 2);
    while (pushing) {
      for (int i = 0; i < 480; i++) { float v = 0.5f * sinf(2 * 3.14159265f * 440 * (float)(n + i) / 48000.f); buf[2 * i] = v; buf[2 * i + 1] = v; }
      if (!EXT) host.pushAudio(buf.data(), 480, nowNs() + 10000000);
      n += 480; next += 10000000;
      while (nowNs() < next) sleepMs(1);
    }
  });
  Listener l({Endpoint{0x7F000001, proxyPort}}, 0, "spk", "", "q0000001");
  l.rx.setConceal(conceal);
  l.start(err);
  l.rx.setOutputLatencyNs(12000000);
  HeardClock hc(48000);
  int64_t frame = 0; uint64_t t0 = nowNs(); int64_t next = (int64_t)nowNs();
  std::vector<float> out(256); float prev = 0; bool havePrev = false; Result res;
  while ((nowNs() - t0) < (uint64_t)(secs * 1e9)) {
    double s = (nowNs() - t0) / 1e9;
    int64_t est = (int64_t)nowNs() + 12000000 + 2 * 128 * 1000000000ll / 48000;
    l.rx.render(out.data(), 128, hc.update(frame, est), 48000);
    if (s > 4) for (int i = 0; i < 128; i++) {
      float v = out[2 * i];
      if (havePrev && fabsf(v - prev) > 0.15f) res.clicks++;
      res.peak = std::max<double>(res.peak, fabsf(v));
      prev = v; havePrev = true;
    }
    frame += 128; next += 128ll * 1000000000ll / 48000;
    while ((int64_t)nowNs() < next) std::this_thread::sleep_for(std::chrono::microseconds(200));
  }
  auto st = l.stats();
  res.repaired = st.repaired; res.lost = st.lost; res.late = st.late; res.np = st.nowPlaying; res.buf = host.bufferMs();
  pushing = false; pusher.join(); l.stop(); run = false; up.join(); down.join(); if (!EXT) host.stop();
  return res;
}

int main(int argc, char** argv) {
  if (argc > 1 && std::string(argv[1]) == "ext") {   // listen to a host already running on port 5810 (the Mac app's code)
    EXT = true; bool b24 = argc > 2 && atoi(argv[2]);
    Result r = run(5810, 5940, true, b24, true, true, false, 12);
    printf("ext host (%s): clicks=%d lost=%d late=%d repaired=%d peak=%.2f np='%s'\n", b24 ? "24-bit" : "16-bit", r.clicks, r.lost, r.late, r.repaired, r.peak, r.np.c_str());
    return !(r.repaired > 10 && r.peak > 0.4);
  }
  auto show = [](const char* n, const Result& r) { printf("%-34s clicks=%d lost=%d late=%d repaired=%d peak=%.2f buf=%.0f ms np='%s'\n", n, r.clicks, r.lost, r.late, r.repaired, r.peak, r.buf, r.np.c_str()); };
  Result clean   = run(5821, 5921, false, false, false, true, false); show("clean link", clean);
  Result plain   = run(5822, 5922, true,  false, false, false, false); show("loss, nothing on", plain);
  Result conceal = run(5823, 5923, true,  false, false, true,  false); show("loss, conceal", conceal);
  Result repair  = run(5824, 5924, true,  false, true,  false, false); show("loss, repair", repair);
  Result both24  = run(5825, 5925, true,  true,  true,  true,  false); show("loss, 24-bit + repair + conceal", both24);
  Result clean24 = run(5826, 5926, false, true,  false, true,  false); show("clean, 24-bit", clean24);
  Result adapt   = run(5827, 5927, true,  false, false, false, true, 14); show("loss, adaptive delay", adapt);
  CHECK(clean.clicks <= 2 && clean.peak > 0.4, "clean link: tone plays with no clicks");
  CHECK(plain.clicks > 10, "loss with everything off clicks (baseline)");
  CHECK(conceal.clicks < plain.clicks / 4, "concealment cuts clicks at least in half");
  CHECK(repair.repaired > 20, "repair packets rebuilt lost packets");
  CHECK(repair.clicks < plain.clicks / 4, "repair removes most clicks");
  CHECK(both24.repaired > 20 && both24.clicks < plain.clicks / 4 && both24.peak > 0.4, "24-bit with repair works under loss");
  CHECK(clean24.clicks <= 2 && clean24.peak > 0.45 && clean24.peak < 0.55, "24-bit clean: right level, no clicks");
  CHECK(plain.np == "Test Song - Artist", "now-playing text reaches the speaker");
  CHECK(adapt.buf > plain.buf + 5, "adaptive delay grew the delay after losses");
  printf(fails ? "QUALITY TEST FAILED\n" : "QUALITY TEST PASSED\n");
  return fails ? 1 : 0;
}

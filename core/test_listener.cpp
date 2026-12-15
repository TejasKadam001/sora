// Mac-side test of the shared core: acts like a Windows/Android speaker with a fake audio device.
#include "usc.h"
#include <cstdio>
#include <cmath>
#include <cstdlib>
using namespace usc;
int main(int argc, char** argv) {
  const char* ip = argc > 1 ? argv[1] : "127.0.0.1";
  int secs = argc > 2 ? atoi(argv[2]) : 12;
  if (argc > 1 && std::string(ip) == "discover") {
    auto f = discover(1500);
    for (auto& h : f) { printf("found %s:", h.name.c_str()); for (auto& e : h.endpoints) printf(" %s:%u", e.str().c_str(), e.port); printf("\n"); }
    return f.empty() ? 1 : 0;
  }
  Endpoint e; if (!Endpoint::parse(ip, kDefaultPort, e)) { puts("bad address"); return 2; }
  Listener l({e}, 0, "core-test");
  std::string err; if (!l.start(err)) { puts(err.c_str()); return 3; }
  const int frames = 128, rate = 48000;           // 2.7 ms buffers like WASAPI low-latency
  const int64_t deviceLatency = 12000000;         // pretend the device adds 12 ms
  l.rx.setOutputLatencyNs(deviceLatency);
  HeardClock hc(rate);
  int64_t frame = 0; uint64_t t0 = nowNs(); int64_t next = (int64_t)nowNs();
  std::vector<float> out(frames * 2);
  int64_t nonzero = 0, total = 0;
  while ((nowNs() - t0) / 1000000000ull < (uint64_t)secs) {
    // the "device" asks for audio ~ one buffer ahead, with some scheduling jitter
    int64_t est = (int64_t)nowNs() + deviceLatency + 2 * (int64_t)frames * 1000000000ll / rate;
    est += (rand() % 400000) - 200000;           // +-0.2 ms timestamp noise
    int64_t heard = hc.update(frame, est);
    l.rx.render(out.data(), frames, heard, rate);
    for (float v : out) { total++; if (std::fabs(v) > 1e-4f) nonzero++; }
    frame += frames;
    if (frame % (rate * 5) < frames) { auto q = l.stats(); printf("  t=%lds slips=%d relocks=%d lost=%d late=%d offset=%.4fms\n", (long)((nowNs()-t0)/1000000000ull), q.slips, q.relocks, q.lost, q.late, q.offsetMs); fflush(stdout); }
    next += (int64_t)frames * 1000000000ll / rate;
    while ((int64_t)nowNs() < next) std::this_thread::sleep_for(std::chrono::microseconds(200));
  }
  auto s = l.stats();
  printf("link=%s reachable=%d connected=%d rtt=%.3fms offset=%.3fms packets=%d lost=%d late=%d slips=%d relocks=%d lead=%.1fms nonzero=%.1f%%\n",
         s.link.c_str(), s.reachable, s.connected, s.rttMs, s.offsetMs, s.packets, s.lost, s.late, s.slips, s.relocks, l.rx.leadMs(), 100.0 * nonzero / total);
  l.stop();
  return 0;
}

// Test helper: a C++ host that plays a 440 Hz tone. tonehost <port> <bit24 0/1> <repair 0/1> <seconds>
#include "usc.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
using namespace usc;
int main(int argc, char** argv) {
  uint16_t port = atoi(argv[1]); Host h("cpphost", port); h.setQuality(atoi(argv[2]), atoi(argv[3]), false); h.setNowPlaying("From C++ host");
  std::string err; if (!h.start(err)) return 2;
  double secs = atof(argv[4]); uint64_t t0 = nowNs(), next = nowNs(); int64_t n = 0; std::vector<float> buf(960);
  while ((nowNs() - t0) < secs * 1e9) {
    for (int i = 0; i < 480; i++) { float v = 0.5f * sinf(6.2831853f * 440 * (n + i) / 48000.f); buf[2 * i] = buf[2 * i + 1] = v; }
    h.pushAudio(buf.data(), 480, nowNs() + 10000000); n += 480; next += 10000000; while (nowNs() < next) sleepMs(1);
  }
}

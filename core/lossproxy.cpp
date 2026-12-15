// Test helper: forwards UDP between a listener and a host, dropping every Nth audio packet.
//   lossproxy <listenPort> <hostPort> <dropEvery> <seconds>
#include "usc.h"
#include <cstdio>
#include <cstdlib>
using namespace usc;
int main(int argc, char** argv) {
  if (argc < 5) return 2;
  uint16_t lp = atoi(argv[1]), hp = atoi(argv[2]); int every = atoi(argv[3]); double secs = atof(argv[4]);
  Udp front, back; std::string err; front.open(lp, err); back.open(0, err);
  Endpoint client, host{0x7F000001, hp}; std::atomic<bool> have{false}, run{true}; std::atomic<int> seen{0}, dropped{0};
  std::thread up([&] { std::vector<uint8_t> b(4096); while (run) { Endpoint f; int n = front.recv(b.data(), b.size(), f); if (n > 0) { client = f; have = true; back.send(b.data(), n, host); } } });
  std::thread down([&] { std::vector<uint8_t> b(4096); while (run) { Endpoint f; int n = back.recv(b.data(), b.size(), f); if (n <= 0 || !have) continue;
    if (n > 5 && b[4] == kAudio) { int k = ++seen; if (every > 0 && k % every == 0) { dropped++; continue; } }
    front.send(b.data(), n, client); } });
  sleepMs((int)(secs * 1000)); run = false; up.join(); down.join();
  printf("proxy: %d audio packets seen, %d dropped\n", seen.load(), dropped.load());
}

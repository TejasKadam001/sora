// A small QR code encoder (byte mode, error correction M, versions 1 to 10). Returns the modules of the code, true = dark.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace qr {
typedef std::vector<std::vector<bool>> Grid;

static const int kEccPerBlock[11] = {-1, 10, 16, 26, 18, 24, 16, 18, 22, 22, 26};   // level M
static const int kNumBlocks[11] = {-1, 1, 1, 1, 2, 2, 4, 4, 4, 5, 5};               // level M

inline int rawModules(int ver) {
  int r = (16 * ver + 128) * ver + 64;
  if (ver >= 2) { int a = ver / 7 + 2; r -= (25 * a - 10) * a - 55; if (ver >= 7) r -= 36; }
  return r;
}
inline int dataCodewords(int ver) { return rawModules(ver) / 8 - kEccPerBlock[ver] * kNumBlocks[ver]; }

inline uint8_t gfMul(uint8_t x, uint8_t y) {
  int z = 0;
  for (int i = 7; i >= 0; i--) { z = (z << 1) ^ ((z >> 7) * 0x11D); z ^= ((y >> i) & 1) * x; }
  return (uint8_t)z;
}
inline std::vector<uint8_t> rsDivisor(int degree) {
  std::vector<uint8_t> r(degree, 0); r[degree - 1] = 1;
  uint8_t root = 1;
  for (int i = 0; i < degree; i++) {
    for (int j = 0; j < degree; j++) { r[j] = gfMul(r[j], root); if (j + 1 < degree) r[j] ^= r[j + 1]; }
    root = gfMul(root, 0x02);
  }
  return r;
}
inline std::vector<uint8_t> rsRemainder(const std::vector<uint8_t>& data, const std::vector<uint8_t>& div) {
  std::vector<uint8_t> r(div.size(), 0);
  for (uint8_t b : data) {
    uint8_t f = b ^ r[0];
    r.erase(r.begin()); r.push_back(0);
    for (size_t i = 0; i < r.size(); i++) r[i] ^= gfMul(div[i], f);
  }
  return r;
}

struct Code {
  int ver, size;
  Grid m, fn;
  void setFn(int x, int y, bool dark) { m[y][x] = dark; fn[y][x] = true; }
  void finder(int cx, int cy) {
    for (int dy = -4; dy <= 4; dy++) for (int dx = -4; dx <= 4; dx++) {
      int d = std::max(std::abs(dx), std::abs(dy)), x = cx + dx, y = cy + dy;
      if (x >= 0 && x < size && y >= 0 && y < size) setFn(x, y, d != 2 && d != 4);
    }
  }
  void align(int cx, int cy) { for (int dy = -2; dy <= 2; dy++) for (int dx = -2; dx <= 2; dx++) setFn(cx + dx, cy + dy, std::max(std::abs(dx), std::abs(dy)) != 1); }
  std::vector<int> alignPos() const {
    if (ver == 1) return {};
    int n = ver / 7 + 2, step = (ver * 8 + n * 3 + 5) / (n * 4 - 4) * 2;
    std::vector<int> r(n); r[0] = 6;
    for (int i = n - 1, pos = size - 7; i >= 1; i--, pos -= step) r[i] = pos;
    return r;
  }
  void formatBits(int mask) {
    int data = (0 << 3) | mask;   // level M = 0
    int rem = data;
    for (int i = 0; i < 10; i++) rem = (rem << 1) ^ ((rem >> 9) * 0x537);
    int bits = ((data << 10) | rem) ^ 0x5412;
    auto bit = [&](int i) { return ((bits >> i) & 1) != 0; };
    for (int i = 0; i <= 5; i++) setFn(8, i, bit(i));
    setFn(8, 7, bit(6)); setFn(8, 8, bit(7)); setFn(7, 8, bit(8));
    for (int i = 9; i < 15; i++) setFn(14 - i, 8, bit(i));
    for (int i = 0; i < 8; i++) setFn(size - 1 - i, 8, bit(i));
    for (int i = 8; i < 15; i++) setFn(8, size - 15 + i, bit(i));
    setFn(8, size - 8, true);
  }
  void drawFunctions() {
    for (int i = 0; i < size; i++) { setFn(6, i, i % 2 == 0); setFn(i, 6, i % 2 == 0); }
    finder(3, 3); finder(size - 4, 3); finder(3, size - 4);
    auto ap = alignPos(); int n = (int)ap.size();
    for (int i = 0; i < n; i++) for (int j = 0; j < n; j++)
      if (!((i == 0 && j == 0) || (i == 0 && j == n - 1) || (i == n - 1 && j == 0))) align(ap[i], ap[j]);
    formatBits(0);
    if (ver >= 7) {
      int rem = ver;
      for (int i = 0; i < 12; i++) rem = (rem << 1) ^ ((rem >> 11) * 0x1F25);
      long bits = ((long)ver << 12) | rem;
      for (int i = 0; i < 18; i++) {
        bool c = ((bits >> i) & 1) != 0; int a = size - 11 + i % 3, b = i / 3;
        setFn(a, b, c); setFn(b, a, c);
      }
    }
  }
  void place(const std::vector<uint8_t>& cw) {
    size_t i = 0, total = cw.size() * 8;
    for (int right = size - 1; right >= 1; right -= 2) {
      if (right == 6) right = 5;
      for (int vert = 0; vert < size; vert++) for (int j = 0; j < 2; j++) {
        int x = right - j; bool up = ((right + 1) & 2) == 0; int y = up ? size - 1 - vert : vert;
        if (!fn[y][x] && i < total) { m[y][x] = ((cw[i >> 3] >> (7 - (i & 7))) & 1) != 0; i++; }
      }
    }
  }
  void applyMask(int mask) {
    for (int y = 0; y < size; y++) for (int x = 0; x < size; x++) {
      bool inv = false;
      switch (mask) {
        case 0: inv = (x + y) % 2 == 0; break; case 1: inv = y % 2 == 0; break; case 2: inv = x % 3 == 0; break;
        case 3: inv = (x + y) % 3 == 0; break; case 4: inv = (x / 3 + y / 2) % 2 == 0; break;
        case 5: inv = x * y % 2 + x * y % 3 == 0; break; case 6: inv = (x * y % 2 + x * y % 3) % 2 == 0; break;
        default: inv = ((x + y) % 2 + x * y % 3) % 2 == 0; break;
      }
      if (!fn[y][x] && inv) m[y][x] = !m[y][x];
    }
  }
  int penalty() const {
    int score = 0;
    for (int pass = 0; pass < 2; pass++) {   // rows, then columns: runs of 5 or more, and finder-like patterns
      for (int a = 0; a < size; a++) {
        int run = 0; bool last = false; int hist[7] = {0};
        for (int b = 0; b < size; b++) {
          bool v = pass ? m[b][a] : m[a][b];
          if (b > 0 && v == last) { run++; if (run == 5) score += 3; else if (run > 5) score++; } else run = 1;
          last = v;
        }
        (void)hist;
        for (int b = 0; b + 10 < size; b++) {
          auto g = [&](int k) { return pass ? (bool)m[b + k][a] : (bool)m[a][b + k]; };
          bool p1 = g(0) && !g(1) && g(2) && g(3) && g(4) && !g(5) && g(6) && !g(7) && !g(8) && !g(9) && !g(10);
          bool p2 = !g(0) && !g(1) && !g(2) && !g(3) && g(4) && !g(5) && g(6) && g(7) && g(8) && !g(9) && g(10);
          if (p1) score += 40; if (p2) score += 40;
        }
      }
    }
    for (int y = 0; y + 1 < size; y++) for (int x = 0; x + 1 < size; x++) { bool c = m[y][x]; if (c == m[y][x + 1] && c == m[y + 1][x] && c == m[y + 1][x + 1]) score += 3; }
    int dark = 0; for (auto& r : m) for (bool v : r) dark += v;
    int total = size * size, k = (std::abs(dark * 20 - total * 10) + total - 1) / total - 1;
    return score + k * 10;
  }
};

inline Grid encode(const std::string& text) {
  int ver = 1;
  for (; ver <= 10; ver++) {
    int capBits = dataCodewords(ver) * 8, need = 4 + (ver < 10 ? 8 : 16) + (int)text.size() * 8;
    if (need <= capBits) break;
  }
  if (ver > 10) return {};
  std::vector<bool> bits;
  auto put = [&](unsigned v, int n) { for (int i = n - 1; i >= 0; i--) bits.push_back((v >> i) & 1); };
  put(4, 4); put((unsigned)text.size(), ver < 10 ? 8 : 16);
  for (unsigned char c : text) put(c, 8);
  size_t cap = (size_t)dataCodewords(ver) * 8;
  put(0, (int)std::min<size_t>(4, cap - bits.size()));
  while (bits.size() % 8) bits.push_back(false);
  for (unsigned pad = 0xEC; bits.size() < cap; pad ^= 0xEC ^ 0x11) put(pad, 8);
  std::vector<uint8_t> data(cap / 8, 0);
  for (size_t i = 0; i < bits.size(); i++) data[i >> 3] |= (uint8_t)(bits[i] << (7 - (i & 7)));

  int nb = kNumBlocks[ver], eccLen = kEccPerBlock[ver], raw = rawModules(ver) / 8, shortBlocks = nb - raw % nb, shortLen = raw / nb;
  std::vector<std::vector<uint8_t>> blocks; auto div = rsDivisor(eccLen);
  for (int i = 0, k = 0; i < nb; i++) {
    int len = shortLen - eccLen + (i < shortBlocks ? 0 : 1);
    std::vector<uint8_t> d(data.begin() + k, data.begin() + k + len); k += len;
    auto e = rsRemainder(d, div);
    if (i < shortBlocks) d.push_back(0);   // keeps columns aligned for interleaving; skipped below
    d.insert(d.end(), e.begin(), e.end());
    blocks.push_back(d);
  }
  std::vector<uint8_t> all;
  for (int i = 0; i < (int)blocks[0].size(); i++) for (int j = 0; j < nb; j++)
    if (i != shortLen - eccLen || j >= shortBlocks) all.push_back(blocks[j][i]);

  Code c; c.ver = ver; c.size = ver * 4 + 17;
  c.m.assign(c.size, std::vector<bool>(c.size, false)); c.fn = c.m;
  c.drawFunctions(); c.place(all);
  int best = 0, bestScore = 1 << 30;
  for (int mk = 0; mk < 8; mk++) {
    c.applyMask(mk); c.formatBits(mk);
    int s = c.penalty(); if (s < bestScore) { bestScore = s; best = mk; }
    c.applyMask(mk);
  }
  c.applyMask(best); c.formatBits(best);
  return c.m;
}
}  // namespace qr

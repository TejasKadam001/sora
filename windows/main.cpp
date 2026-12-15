// Sora for Windows: play in sync with another device (Listen), or share this PC's sound (Play).
// The whole window is drawn with GDI+ so it looks like the Mac and Android apps: black grainy page, soft cards,
// a drifting blue status banner, floating navigation.
#include <algorithm>
using std::min;
using std::max;
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <gdiplus.h>
#include <shlwapi.h>
#include <commdlg.h>
#ifndef EM_SETCUEBANNER
#define EM_SETCUEBANNER (0x1500 + 1)
#endif
#include <iphlpapi.h>
#include <shellapi.h>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include "../core/usc.h"
#include "loopback_in.h"
#include "qr.h"
#include "songs.h"
#include "wasapi_out.h"

using namespace Gdiplus;

enum { WM_FOUND = WM_APP + 1, WM_TRAY = WM_APP + 2 };
static const float kW = 460, kH = 840;
static float kLeft = 16, kCardW = 428;
static bool gWide = false, gTwo = false;
static float gColX0 = 16, gColW = 428, gColY[2] = {0, 0}; static int gCur = 0;
static float gMX = -1000, gMY = -1000, gSideY = -1;

// ------------------------------------------------------------------ state
static HWND gWnd, gEdAddr, gEdCode, gEdName, gEdLink;
static HFONT gEditFont;
static HBRUSH gEditBrush;
static int gTab = 0;  // 0 Play, 1 Speakers, 2 Listen, 3 Settings
static float gScroll = 0, gContentH = 0, gScale = 1;
static std::string gIni, gDevFile, gError;

static std::unique_ptr<usc::Host> gHost;
static std::unique_ptr<LoopbackIn> gCap;
static std::unique_ptr<SongPlayer> gSongs;
static std::unique_ptr<usc::Listener> gListener;
static std::unique_ptr<WasapiOut> gOut;
static std::vector<usc::Found> gFound;
static std::mutex gFoundMx;
static std::atomic<bool> gScanning{false};

static bool gJoined = false, gSharing = false, gExclusive = false, gRequirePin = true, gAutoJoin = true, gAutoStart = false;
static int gMaster = 100, gMargin = 25;
static bool gMuteAll = false;
static std::string gPin, gJoinName, gJoinAddr, gDeviceId, gName;
static unsigned long gAppPid = 0;
static std::string gAppName;
static int gShareKind = 0;   // 0 whole PC, 1 one app, 2 line-in
static ULONGLONG gLastGood = 0;
static int gTick = 0;
static std::vector<std::string> gLocalIps;
static std::vector<usc::Peer> gPeers;
static std::string gDesc;
// quality options
static bool qConceal = true, qRepair = true, q24 = false, qAdaptive = true, gSpeak = false, gSongsHere = true;
static int gZoneSrc[3] = {0, 0, 0};   // per zone: 0 auto, 1 songs, 2 live
// songs
static std::vector<Song> gQueue;
static bool gShowLink = false;
static bool gDenied = false, gJoinPersisted = false, gAutoTried = false;
static ULONGLONG gLastRejoin = 0;
static std::vector<usc::Endpoint> gJoinCands; static std::string gJoinPin;
// look and feel
static bool gOnboarded = false;
static int gOnbStep = 0;
static std::string gToast; static ULONGLONG gToastUntil = 0;
static int gLastBits = 0;
static float gConn = 0, gConnTarget = 0, gLevel = 0, gNavX = -1;
static ULONGLONG gStart = 0, gTabStart = 0;
static int gCardIdx = 0;
struct Ripple { float x, y; ULONGLONG t0; };
static std::vector<Ripple> gRipples;
static ULONGLONG gBurst = 0; static float gPrevTarget = 0, gScoreShown = -1;
static bool gFullscreen = false;
static std::string gSpoken;
static Image* gLogo = nullptr;
static qr::Grid gQr; static std::string gQrText;

// ------------------------------------------------------------------ small helpers
static std::wstring W(const std::string& s) {
  if (s.empty()) return L"";
  int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
  std::wstring w(n, 0);
  MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
  return w;
}
static std::string computerName() {
  char b[256]; DWORD n = sizeof b;
  return GetComputerNameA(b, &n) ? std::string(b, n) : "Windows PC";
}
static std::string getText(HWND h) { char b[512]; GetWindowTextA(h, b, sizeof b); return b; }
static std::string iniGet(const char* sec, const char* key, const char* def = "") {
  char b[1024]; GetPrivateProfileStringA(sec, key, def, b, sizeof b, gIni.c_str()); return b;
}
static void iniSet(const char* sec, const char* key, const std::string& v) { WritePrivateProfileStringA(sec, key, v.c_str(), gIni.c_str()); }
static std::string num(int v) { return std::to_string(v); }
static std::string gLogPath;
static void logf(const std::string& what) {   // %LOCALAPPDATA%\Sora.log: what the app tried, in order (kept small)
  if (gLogPath.empty()) return;
  FILE* f = fopen(gLogPath.c_str(), "ab"); if (!f) return;
  SYSTEMTIME t; GetLocalTime(&t);
  fprintf(f, "%02d:%02d:%02d %s\r\n", t.wHour, t.wMinute, t.wSecond, what.c_str()); fclose(f);
}
static void iniBool(const char* sec, const char* key, bool v) { iniSet(sec, key, v ? "1" : "0"); }
static std::string trim(std::string s) {
  while (!s.empty() && isspace((unsigned char)s.back())) s.pop_back();
  size_t i = 0; while (i < s.size() && isspace((unsigned char)s[i])) i++;
  return s.substr(i);
}

static void loadFile(const std::string& path, std::string& out) {
  out.clear();
  if (FILE* f = fopen(path.c_str(), "rb")) { char b[4096]; size_t n; while ((n = fread(b, 1, sizeof b, f)) > 0) out.append(b, n); fclose(f); }
}
static void saveDevices() {
  if (!gHost) return;
  if (FILE* f = fopen(gDevFile.c_str(), "wb")) { std::string s = gHost->saveSettings(); fwrite(s.data(), 1, s.size(), f); fclose(f); }
}

static std::vector<std::string> localIps() {
  std::vector<std::string> out;
  ULONG size = 0;
  GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr, nullptr, &size);
  std::vector<uint8_t> mem(size);
  auto* list = (IP_ADAPTER_ADDRESSES*)mem.data();
  if (GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr, list, &size) == NO_ERROR) {
    for (auto* a = list; a; a = a->Next) {
      if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
      for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
        if (u->Address.lpSockaddr->sa_family != AF_INET) continue;
        usc::Endpoint e; e.ip = ntohl(((sockaddr_in*)u->Address.lpSockaddr)->sin_addr.s_addr);
        out.push_back(e.str());
      }
    }
  }
  return out;
}

static std::vector<std::pair<DWORD, std::string>> listApps() {
  std::vector<std::pair<DWORD, std::string>> apps;
  struct Ctx { std::vector<std::pair<DWORD, std::string>>* v; } c{&apps};
  EnumWindows([](HWND h, LPARAM p) -> BOOL {
    auto* c = (Ctx*)p;
    if (!IsWindowVisible(h) || GetWindow(h, GW_OWNER) || GetWindowTextLengthA(h) == 0) return TRUE;
    DWORD pid = 0; GetWindowThreadProcessId(h, &pid);
    if (pid == GetCurrentProcessId()) return TRUE;
    for (auto& a : *c->v) if (a.first == pid) return TRUE;
    HANDLE ph = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!ph) return TRUE;
    char path[MAX_PATH]; DWORD n = sizeof path;
    std::string name;
    if (QueryFullProcessImageNameA(ph, 0, path, &n)) { name = path; size_t s = name.find_last_of("\\/"); if (s != std::string::npos) name = name.substr(s + 1); if (name.size() > 4) name.resize(name.size() - 4); }
    CloseHandle(ph);
    if (!name.empty()) c->v->push_back({pid, name});
    return TRUE;
  }, (LPARAM)&c);
  std::sort(apps.begin(), apps.end(), [](auto& a, auto& b) { return _stricmp(a.second.c_str(), b.second.c_str()) < 0; });
  return apps;
}

static void setAutoStart(bool on) {
  HKEY k;
  if (RegOpenKeyExA(HKEY_CURRENT_USER, "Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE, &k) != ERROR_SUCCESS) return;
  RegDeleteValueA(k, "UniversalSyncCast");
  if (on) {
    char p[MAX_PATH]; GetModuleFileNameA(nullptr, p, sizeof p);
    std::string v = std::string("\"") + p + "\" --hidden";
    RegSetValueExA(k, "Sora", 0, REG_SZ, (const BYTE*)v.c_str(), (DWORD)v.size() + 1);
  } else RegDeleteValueA(k, "Sora");
  RegCloseKey(k);
  gAutoStart = on;
}

// Says "Now playing ..." with the Windows voice. Only letters, digits and spaces are passed on.
static void speak(const std::string& title) {
  std::string t; for (unsigned char c : title) t += (isalnum(c) || c == ' ' || c >= 128) ? (char)c : ' ';
  std::string cmd = "powershell.exe -NoProfile -WindowStyle Hidden -Command \"Add-Type -AssemblyName System.Speech; (New-Object System.Speech.Synthesis.SpeechSynthesizer).Speak('Now playing " + t + "')\"";
  STARTUPINFOA si{}; si.cb = sizeof si; PROCESS_INFORMATION pi{};
  std::vector<char> c(cmd.begin(), cmd.end()); c.push_back(0);
  if (CreateProcessA(nullptr, c.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) { CloseHandle(pi.hThread); CloseHandle(pi.hProcess); }
}

static bool songsOn() { return gSongs && gSongs->running(); }
static bool anyOn() { return gSharing || songsOn(); }

// ------------------------------------------------------------------ immediate-mode drawing
struct Hit { RectF r; bool slider = false, fixed = false; std::function<void()> fn; std::function<void(double)> setv; };
static std::vector<Hit> gHits;
static Hit gDrag;
static bool gDragging = false;
static Graphics* G = nullptr;
static bool gDry = false, gFixedLayer = false;
static const FontFamily *gFam = nullptr, *gSerif = nullptr;
static float gW = kW, gH = kH;

static float gAlphaMul = 1;   // cards fade in through this
static Color col(unsigned rgb, int a = 255) { return Color((BYTE)(a * gAlphaMul), (rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255); }
static const unsigned WHITE = 0xFFFFFF, CARD = 0x0E1217, CARDLINE = 0x232B34, MUTED = 0x8E99A6, DIM = 0x66717D, FIELD = 0x151B22;
static const unsigned BLUE = 0x6BA7D8, BLUE2 = 0x2F6FB5, CORAL = 0xE5705C, AMBER = 0xE3A13B, MINT = 0x5FD0A5, INK = 0x000001;

static Font* font(float px, bool bold, bool serif = false) {
  static std::map<int, Font*> cache;
  int k = ((int)(px * 10) * 2 + (bold ? 1 : 0)) * 2 + (serif ? 1 : 0);
  auto it = cache.find(k);
  if (it != cache.end()) return it->second;
  return cache[k] = new Font(serif ? gSerif : gFam, px, bold ? FontStyleBold : FontStyleRegular, UnitPixel);
}
static float measure(const std::string& s, float px, bool bold, bool serif = false) {
  RectF b; StringFormat sf(StringFormat::GenericTypographic()); sf.SetFormatFlags(StringFormatFlagsMeasureTrailingSpaces | StringFormatFlagsNoWrap);
  G->MeasureString(W(s).c_str(), -1, font(px, bold, serif), PointF(0, 0), &sf, &b);
  return b.Width;
}
static void text(const std::string& s, float x, float y, float px, unsigned rgb = WHITE, bool bold = false, int alpha = 255, bool serif = false) {
  if (gDry) return;
  SolidBrush br(col(rgb, alpha)); StringFormat sf(StringFormat::GenericTypographic()); sf.SetFormatFlags(StringFormatFlagsNoWrap);
  G->DrawString(W(s).c_str(), -1, font(px, bold, serif), PointF(x, y), &sf, &br);
}
static void textR(const std::string& s, float xr, float y, float px, unsigned rgb = WHITE, bool bold = false, int alpha = 255, bool serif = false) {
  text(s, xr - measure(s, px, bold, serif), y, px, rgb, bold, alpha, serif);
}
static void textC(const std::string& s, float cx, float y, float px, unsigned rgb = WHITE, bool bold = false, int alpha = 255, bool serif = false) {
  text(s, cx - measure(s, px, bold, serif) / 2, y, px, rgb, bold, alpha, serif);
}
// wrapped paragraph; returns its height
static float para(const std::string& s, float x, float y, float w, float px, unsigned rgb, bool serif = false, int alpha = 255, bool center = false) {
  StringFormat sf(StringFormat::GenericDefault()); RectF box(x, y, w, 2000), b;
  if (center) sf.SetAlignment(StringAlignmentCenter);
  G->MeasureString(W(s).c_str(), -1, font(px, false, serif), box, &sf, &b);
  if (!gDry) { SolidBrush br(col(rgb, alpha)); G->DrawString(W(s).c_str(), -1, font(px, false, serif), RectF(x, y, w, b.Height + 4), &sf, &br); }
  return b.Height + 4;
}
static void rrect(GraphicsPath& p, float x, float y, float w, float h, float r) {
  float d = min(r * 2, min(w, h));
  p.AddArc(x, y, d, d, 180, 90); p.AddArc(x + w - d, y, d, d, 270, 90);
  p.AddArc(x + w - d, y + h - d, d, d, 0, 90); p.AddArc(x, y + h - d, d, d, 90, 90); p.CloseFigure();
}
static void fillR(float x, float y, float w, float h, float r, unsigned rgb, int alpha = 255) {
  if (gDry) return; GraphicsPath p; rrect(p, x, y, w, h, r); SolidBrush b(col(rgb, alpha)); G->FillPath(&b, &p);
}
static void strokeR(float x, float y, float w, float h, float r, unsigned rgb, int alpha = 255) {
  if (gDry) return; GraphicsPath p; rrect(p, x + 0.5f, y + 0.5f, w - 1, h - 1, r); Pen pen(col(rgb, alpha), 1); G->DrawPath(&pen, &p);
}
static void gradR(float x, float y, float w, float h, float r, unsigned c1, unsigned c2, int alpha = 255) {
  if (gDry) return; GraphicsPath p; rrect(p, x, y, w, h, r);
  LinearGradientBrush br(PointF(x, y), PointF(x + w, y + h), col(c1, alpha), col(c2, alpha)); G->FillPath(&br, &p);
}
static bool isHover(float x, float y, float w, float h) {
  if (gDry || gDragging) return false;
  float yy = gFixedLayer ? gMY : gMY + gScroll;
  return gMX >= x && gMX <= x + w && yy >= y && yy <= y + h;
}
static void addHit(float x, float y, float w, float h, std::function<void()> fn) {
  if (gDry) return; Hit hi; hi.r = RectF(x, y, w, h); hi.fn = std::move(fn); hi.fixed = gFixedLayer; gHits.push_back(std::move(hi));
}

// A pill button. Returns its width. filled = light-blue gradient (or the tint); otherwise an outline.
static float pill(const std::string& label, float x, float y, std::function<void()> fn, bool filled = true, bool small = false, unsigned tint = INK, bool enabled = true, float wFixed = 0) {
  float px = small ? 12.f : 14.f, padX = small ? 12.f : 18.f, h = small ? 26.f : 38.f;
  float w = wFixed > 0 ? wFixed : measure(label, px, true) + padX * 2;
  if (!gDry) {
    int a = enabled ? 255 : 90; bool hv = enabled && isHover(x, y, w, h);
    if (filled) { if (tint == INK) gradR(x, y, w, h, h / 2, hv ? 0xB8DAEE : 0x9CC6DE, hv ? 0x5F8FC0 : 0x4A78A8, a); else fillR(x, y, w, h, h / 2, tint, hv ? 215 : a); }
    else { fillR(x, y, w, h, h / 2, hv ? 0xFFFFFF : 0x000000, hv ? 24 : 60); strokeR(x, y, w, h, h / 2, tint == INK ? (hv ? 0x6A7683 : 0x3A444F) : tint, a); }
    textC(label, x + w / 2, y + (h - px * 1.25f) / 2, px, filled ? WHITE : (tint == INK ? WHITE : tint), true, a);
    if (enabled) addHit(x, y, w, h, std::move(fn));
  }
  return w;
}
static float chip(const std::string& label, float x, float y, bool sel, std::function<void()> fn, unsigned tint = INK) {
  (void)tint;
  float w = measure(label, 12, true) + 24, h = 26;
  if (!gDry) {
    if (sel) fillR(x, y, w, h, 13, WHITE); else { fillR(x, y, w, h, 13, isHover(x, y, w, h) ? 0xFFFFFF : 0x000000, isHover(x, y, w, h) ? 24 : 60); strokeR(x, y, w, h, 13, 0x3A444F); }
    text(label, x + 12, y + 5, 12, sel ? 0x000000 : WHITE, true);
    addHit(x, y, w, h, std::move(fn));
  }
  return w;
}
static void slider(float x, float y, float w, double v, double lo, double hi, unsigned tint, std::function<void(double)> set) {
  if (gDry) return;
  float t = (float)((v - lo) / (hi - lo)); t = max(0.f, min(1.f, t));
  fillR(x, y + 8, w, 4, 2, 0x2A323B); fillR(x, y + 8, w * t, 4, 2, tint);
  SolidBrush kb(col(0xFFFFFF)); float kx = x + w * t;
  G->FillEllipse(&kb, kx - 8, y + 2, 16.f, 16.f);
  Hit h; h.r = RectF(x - 8, y - 4, w + 16, 28); h.slider = true; h.fixed = gFixedLayer; h.setv = [=](double px) { double tt = max(0.0, min(1.0, (px - x) / w)); set(lo + tt * (hi - lo)); };
  gHits.push_back(h);
}
static void toggle(float x, float y, bool on, std::function<void()> fn) {
  if (gDry) return;
  static std::map<long long, float> pos;   // the knob slides
  long long key = (long long)(x * 10) * 1000003LL + (long long)(y * 10) + (gFixedLayer ? 7 : 0);
  float& p = pos.emplace(key, on ? 1.f : 0.f).first->second; p += ((on ? 1.f : 0.f) - p) * 0.3f;
  auto mix = [&](int a, int b) { return (unsigned)(((int)(a + (b - a) * p)) & 0xFF); };
  unsigned rgb = (mix(0x2A, 0x4F) << 16) | (mix(0x32, 0x86) << 8) | mix(0x3B, 0xBD);
  fillR(x, y, 42, 24, 12, rgb);
  SolidBrush kb(col(0xFFFFFF)); G->FillEllipse(&kb, x + 2 + 18 * p, y + 2, 20.f, 20.f);
  addHit(x, y, 42, 24, std::move(fn));
}

static float gCy;  // layout cursor (content coordinates)

// The logo and name: the mark springs and spins in, the letters rise in one by one, then a light sweeps across the name.
static void lockup(float x, float y, float size, float fs) {
  double t = (GetTickCount64() - gStart) / 1000.0;
  float k = (float)max(0.0, min(1.0, t / 0.95)), e = 1 - expf(-6 * k) * cosf(10 * k);   // springy
  if (k >= 1) e = 1;
  if (gLogo && !gDry) {
    float al = min(1.f, k * 2.5f);
    GraphicsState ls = G->Save(); G->TranslateTransform(x + size / 2, y + size / 2); G->RotateTransform((1 - min(1.f, e)) * -140.f); float sc = 0.4f + 0.6f * e; G->ScaleTransform(sc, sc);
    ColorMatrix cm = {1,0,0,0,0, 0,1,0,0,0, 0,0,1,0,0, 0,0,0,al * gAlphaMul,0, 0,0,0,0,1}; ImageAttributes ia; ia.SetColorMatrix(&cm);
    G->DrawImage(gLogo, RectF(-size / 2, -size / 2, size, size), 0, 0, (REAL)gLogo->GetWidth(), (REAL)gLogo->GetHeight(), UnitPixel, &ia); G->Restore(ls);
  }
  const char* name = "Sora"; float tx = x + size + size * 0.28f, ty = y + (size - fs * 1.3f) / 2 + 1, total = 0;
  for (int i = 0; i < 4; i++) total += measure(std::string(1, name[i]), fs, false, true) + 2;
  float cx = tx; float oldA = gAlphaMul;
  for (int i = 0; i < 4; i++) {
    float kk = (float)max(0.0, min(1.0, (t - (0.3 + 0.1 * i)) / 0.7)); kk = 1 - (1 - kk) * (1 - kk) * (1 - kk);
    gAlphaMul = oldA * kk; text(std::string(1, name[i]), cx, ty + (1 - kk) * 12, fs, 0xC9D6E2, false, 255, true);
    cx += measure(std::string(1, name[i]), fs, false, true) + 2;
  }
  gAlphaMul = oldA;
  if (t > 1.4 && !gDry) {   // the sweep
    double ph = fmod((t - 1.4) / 3.4, 1.0); float bx = tx - total * 0.25f + (float)ph * total * 1.5f, bw = total * 0.5f;
    GraphicsState ss = G->Save(); G->SetClip(RectF(bx, ty - 4, bw, fs * 1.6f), CombineModeIntersect);
    cx = tx; for (int i = 0; i < 4; i++) { text(std::string(1, name[i]), cx, ty, fs, 0xFFFFFF, false, 255, true); cx += measure(std::string(1, name[i]), fs, false, true) + 2; }
    G->Restore(ss);
  }
}
// A soft ring that grows and fades around a button while sharing is on.
static void glowRing(float x, float y, float w, float h) {
  if (gDry) return;
  double ph = fmod(GetTickCount64() / 1500.0, 1.0); float g = (float)ph * 10;
  GraphicsPath p; rrect(p, x - g, y - g, w + 2 * g, h + 2 * g, h / 2 + g); Pen pn(col(WHITE, (int)(150 * (1 - ph))), 2.f); G->DrawPath(&pn, &p);
}

// two columns on wide screens: colsBegin(), then colUse(0) / colUse(1) before each card, then colsEnd()
static void colsBegin() { if (!gTwo) return; gColY[0] = gColY[1] = gCy; gCur = 0; kLeft = gColX0; kCardW = (gColW - 16) / 2; }
static void colUse(int i) { if (!gTwo) return; gColY[gCur] = gCy; gCur = i; kLeft = gColX0 + i * ((gColW - 16) / 2 + 16); kCardW = (gColW - 16) / 2; gCy = gColY[i]; }
static void colsEnd() { if (!gTwo) return; gColY[gCur] = gCy; gCy = max(gColY[0], gColY[1]); kLeft = gColX0; kCardW = gColW; }

// ------------------------------------------------------------------ the status banner
// Soft blue-grey cloud, fine rings, a blue wash once connected. The cloud is drawn once and kept.
static Bitmap* cloud(int w, int h) {
  static Bitmap* b = nullptr; static int bw = 0, bh = 0;
  if (b && bw == w && bh == h) return b;
  delete b; b = new Bitmap(w, h, PixelFormat32bppPARGB); bw = w; bh = h;
  Graphics g(b); g.SetSmoothingMode(SmoothingModeAntiAlias);
  { Color cs[3] = {col(0x9CC6DE), col(0x3F6E9B), col(0x0E2238)}; REAL ps[3] = {0, 0.5f, 1};
    LinearGradientBrush br(PointF(0, 0), PointF(0, (REAL)h), cs[0], cs[2]); br.SetInterpolationColors(cs, ps, 3); g.FillRectangle(&br, 0, 0, w, h); }
  unsigned seed = 11; auto rnd = [&] { seed = seed * 1664525u + 1013904223u; return (seed >> 8) / 16777216.f; };
  const unsigned pal[4] = {0x050C14, 0xFFFFFF, 0x1D4670, 0xBFE0F2};
  auto blob = [&](float cx, float cy, float bw2, float bh2, float rot, unsigned rgb, float a) {
    GraphicsPath p; p.AddEllipse(-bw2 / 2, -bh2 / 2, bw2, bh2);
    PathGradientBrush pb(&p); pb.SetCenterColor(col(rgb, (int)(a * 255)));
    Color sur = col(rgb, 0); int n = 1; pb.SetSurroundColors(&sur, &n);
    Color cs[3] = {col(rgb, 0), col(rgb, (int)(a * 120)), col(rgb, (int)(a * 255))}; REAL ps[3] = {0, 0.45f, 1};
    pb.SetInterpolationColors(cs, ps, 3);
    GraphicsState s = g.Save(); g.TranslateTransform(cx, cy); g.RotateTransform(rot); g.FillPath(&pb, &p); g.Restore(s);
  };
  for (int i = 0; i < 7; i++) {
    float bw2 = (0.3f + rnd() * 0.6f) * w * 1.15f, bh2 = (0.3f + rnd() * 0.6f) * h * 1.15f;
    float cx = w / 2 + (rnd() - 0.5f) * w * 0.9f, cy = h / 2 + (rnd() - 0.5f) * h * 0.9f, rot = rnd() * 180;
    blob(cx, cy, bw2, bh2, rot, pal[i % 4], 0.62f);
  }
  blob(w * 0.45f, h * 0.68f, w * 0.34f, h * 0.9f, 0, 0x000000, 0.6f);
  return b;
}

static void tag(const std::string& s, float x, float y) {
  std::string u = s; for (auto& c : u) c = (char)toupper((unsigned char)c);
  float w = measure(u, 10, true) + 22;
  strokeR(x, y, w, 22, 11, WHITE, 140); text(u, x + 11, y + 5, 10, WHITE, true);
}
static void bitTag(int bits, float xr, float y) {
  if (bits <= 0 || gDry) return;
  std::string s = num(bits) + "-bit"; float w = measure(s, 11, true) + 18;
  fillR(xr - w, y, w, 20, 10, WHITE, bits == 24 ? 70 : 36); strokeR(xr - w, y, w, 20, 10, WHITE, 90);
  text(s, xr - w + 9, y + 4, 11, WHITE, true);
}

static void banner(const std::string& label, const std::string& big, const std::string& word, const std::string& sub, bool connected, int bits, const std::string& right, const std::string& nowPlaying, bool showScore = true, float hh = 214, bool mainB = true) {
  if (mainB) { gConnTarget = connected ? 1.f : 0.f; if (connected && gPrevTarget < 0.5f) gBurst = GetTickCount64(); gPrevTarget = connected ? 1.f : 0.f; }
  float cn = mainB ? gConn : (connected ? 1.f : 0.f);
  const float x = kLeft, y = gCy, w = kCardW, h = hh;
  if (!gDry) {
    GraphicsPath clip; rrect(clip, x, y, w, h, 24);
    GraphicsState st = G->Save(); G->SetClip(&clip);
    Bitmap* c = cloud((int)w, (int)h);
    G->SetInterpolationMode(InterpolationModeLowQuality); G->DrawImage(c, x, y, w, h); G->SetInterpolationMode(InterpolationModeDefault);
    if (cn > 0.01f) {   // connected: a cool blue wash and a little more light
      LinearGradientBrush wash(PointF(x + w, y), PointF(x, y + h), col(0x4FB4E6, (int)(cn * 150)), col(0x1C5DA8, (int)(cn * 150)));
      G->FillRectangle(&wash, x, y, w, h);
      SolidBrush lift(col(0x9FD4F2, (int)(cn * 30))); G->FillRectangle(&lift, x, y, w, h);
    }
    double t = GetTickCount64() / 1000.0; float cx = x + w * 0.54f, cy = y + h * 0.30f;
    for (int i = 0; i < 9; i++) {     // rings that ripple outward and fade
      double ph = fmod(t * 0.22 + i / 9.0, 1.0);
      float r = 14 + (float)ph * 210;
      int a = (int)(255 * 0.42 * pow(1 - ph, 1.6) * min(1.0, ph * 8));
      Pen pn(col(WHITE, a), 1.0f); G->DrawEllipse(&pn, cx - r, cy - r, r * 2, r * 2);
    }
    { float pulse = 0.5f + 0.5f * (float)sin(t * 2.2); SolidBrush core(col(WHITE, (int)(90 + 110 * pulse))); float cr = 2.5f + 1.5f * pulse; G->FillEllipse(&core, cx - cr, cy - cr, cr * 2, cr * 2); }
    if (mainB && gBurst) { double be = (GetTickCount64() - gBurst) / 1200.0; if (be < 1) { float br = (float)be * w * 0.9f; Pen bp(col(WHITE, (int)(190 * (1 - be))), 2.5f); G->DrawEllipse(&bp, cx - br, cy - br, br * 2, br * 2); } }
    LinearGradientBrush shade(PointF(x, y + h * 0.45f), PointF(x, y + h), col(0x000000, 0), col(0x000000, 115)); G->FillRectangle(&shade, x, y + h * 0.45f, w, h * 0.56f);
    G->Restore(st);
  }
  tag(label, x + 20, y + 18);
  bitTag(bits, x + w - 20 - measure(right, 13, false) - 10, y + 18);
  textR(right, x + w - 20, y + 20, 13, WHITE, false, 215);
  text(word, x + 20, y + h - 128, 34, WHITE, false, 255, true);
  float ty = y + h - 62;
  for (size_t s0 = 0, e; s0 <= sub.size(); s0 = e + 1) {
    e = sub.find('\n', s0); if (e == std::string::npos) e = sub.size();
    text(sub.substr(s0, e - s0), x + 20, ty, 13, WHITE, false, 215); ty += 17;
    if (e == sub.size()) break;
  }
  if (!nowPlaying.empty()) { text("\xE2\x99\xAA  " + nowPlaying, x + 20, y + h - 82, 13, WHITE, false, 235); }
  if (showScore) {
    textR("/ 100", x + w - 20, y + h - 62, 13, WHITE, false, 190);
    std::string shown = big;
    if (mainB) {   // the score counts up to its value
      if (!big.empty() && isdigit((unsigned char)big[0])) { float tg = (float)atoi(big.c_str()); if (gScoreShown < 0) gScoreShown = 0; gScoreShown += (tg - gScoreShown) * 0.12f; shown = num((int)lroundf(gScoreShown)); }
      else gScoreShown = -1;
    }
    textR(shown, x + w - 20 - measure("/ 100", 13, false) - 6, y + h - 100, 40, WHITE, false, 255, true);
  }
  // live level
  if (!gDry) {
    float lv = max(0.04f, min(1.f, gLevel));
    fillR(x + 20, y + h - 18, w - 40, 4, 2, WHITE, 45);
    fillR(x + 20, y + h - 18, (w - 40) * lv, 4, 2, WHITE, 235);
  }
  gCy += h + 14;
}

// Runs `body(top)` twice (measure, then draw) so the card can be sized to its content. body returns its height.
static void card(const std::function<float(float)>& body) {
  bool wasDry = gDry;
  gDry = true; size_t n = gHits.size();
  float h = body(gCy + 16) + 32;
  gHits.resize(n);
  gDry = wasDry;
  // cards drift up and fade in, one after another, when a page opens
  float k = (float)((GetTickCount64() - gTabStart) / 1000.0 - 0.07 * gCardIdx) / 0.5f; k = max(0.f, min(1.f, k)); k = 1 - (1 - k) * (1 - k) * (1 - k);
  gCardIdx++;
  GraphicsState st = G->Save(); float oldA = gAlphaMul; gAlphaMul = k; G->TranslateTransform(0, (1 - k) * 18);
  fillR(kLeft, gCy, kCardW, h, 22, CARD); strokeR(kLeft, gCy, kCardW, h, 22, CARDLINE);
  body(gCy + 16);
  gAlphaMul = oldA; G->Restore(st);
  gCy += h + 14;
}
static unsigned healthColor(int h) { return h >= 90 ? MINT : h >= 70 ? AMBER : CORAL; }
static const char* healthWord(int h) { return h < 0 ? "Waiting" : h >= 90 ? "Tight" : h >= 70 ? "Good" : "Rough"; }
static float heading(const std::string& s, float y) { text(s, kLeft + 18, y, 20, WHITE, false, 255, true); return 32; }
static float caption(const std::string& s, float y, unsigned rgb = MUTED) { return para(s, kLeft + 18, y, kCardW - 36, 12, rgb) + 2; }
static float captionC(const std::string& s, float y, unsigned rgb = MUTED) { return para(s, kLeft + 18, y, kCardW - 36, 12, rgb, false, 255, true) + 2; }

// ------------------------------------------------------------------ actions
static void scan() {
  if (gScanning.exchange(true)) return;
  std::thread([] {
    auto f = usc::discover(1200);
    { std::lock_guard<std::mutex> g(gFoundMx); gFound = f; }
    gScanning = false;
    PostMessageA(gWnd, WM_FOUND, 0, 0);
  }).detach();
}

static void applyQuality() {
  if (gHost) gHost->setQuality(q24, qRepair, qAdaptive);
  if (gListener) gListener->rx.setConceal(qConceal);
}
static void applyZones() { if (gHost) for (int i = 0; i < 3; i++) gHost->setZoneSource(i, gZoneSrc[i]); }
static void stopSongs() { gSongs.reset(); if (gHost) gHost->setSongsActive(false); }
static void stopShare() { gCap.reset(); gSharing = false; }
static std::string hostTitle() {
  if (songsOn()) return gSongs->title();
  if (gSharing) return gShareKind == 2 ? "Line-in" : (gShareKind == 1 && gAppPid ? gAppName : "This PC's sound");
  return "";
}
static void startShare() {
  if (!gHost) return;
  gError.clear();
  if (gJoined) { gError = "This PC is listening to " + gJoinName + ". Leave it first."; return; }
  if (songsOn()) { gError = "Stop the songs first. Songs and live sound use the same speakers."; return; }
  gCap.reset(new LoopbackIn(*gHost, gShareKind == 1 ? gAppPid : 0, gShareKind == 2));
  std::string err;
  if (!gCap->start(err)) { gError = err; gCap.reset(); return; }
  gSharing = true;
}
static void startHost() {
  if (gHost) return;
  gHost.reset(new usc::Host(gName.empty() ? computerName() : gName));
  std::string saved; loadFile(gDevFile, saved); gHost->loadSettings(saved);
  gHost->setPin(gRequirePin ? gPin : "");
  gHost->setNet(gMargin);
  gHost->setMaster(gMaster, gMuteAll);
  applyQuality(); applyZones();
  std::string err;
  if (!gHost->start(err)) { gError = err + " Is Sora already open?"; gHost.reset(); }
}
static void stopHost() { stopSongs(); stopShare(); saveDevices(); gHost.reset(); }
static void restartHost() { if (gHost && !anyOn()) { stopHost(); startHost(); } }

static void leave(bool user = true) {
  gOut.reset(); gListener.reset(); gJoined = false;
  if (user) { iniSet("join", "auto", "0"); iniSet("app", "mode", "host"); gJoinName.clear(); }
  if (!gHost) startHost();
}
static bool startAudio() {
  gOut.reset(new WasapiOut(gListener->rx, gExclusive));
  std::string err;
  if (!gOut->start(err)) { gError = err; gOut.reset(); return false; }
  gDesc = gOut->description();
  return true;
}
static std::string savedPin(const std::string& name) { return iniGet("pins", name.c_str()); }

// Pressing join is what ends sharing: browsing the Listen page never does.
static void joinWith(const std::vector<usc::Endpoint>& cands, const std::string& label, const std::string& addr, std::string pin) {
  gOut.reset(); gListener.reset(); gJoined = false;
  gError.clear();
  logf("join " + label + " (" + num((int)cands.size()) + " address(es), code " + (pin.empty() ? "none" : "given") + ")");
  if (cands.empty()) { gError = "Pick a host from the list, or type its address."; return; }
  { auto mine = usc::localAddresses();
    for (auto& e : cands) if (std::binary_search(mine.begin(), mine.end(), e.ip)) { gError = "That address is this PC. Open Sora on another device and join that one."; return; } }
  if (pin.empty()) pin = savedPin(label);
  stopHost();
  gListener.reset(new usc::Listener(cands, 0, gName.empty() ? computerName() : gName, pin, gDeviceId));
  std::string err;
  if (!gListener->start(err)) { gError = err; logf("listener failed: " + err); gListener.reset(); startHost(); return; }
  if (!startAudio()) { logf("speaker failed: " + gError); gListener.reset(); startHost(); return; }
  gListener->rx.setConceal(qConceal);
  gJoined = true; gJoinName = label; gJoinAddr = addr; gLastGood = GetTickCount64(); gLastBits = 0;
  gJoinCands = cands; gJoinPin = pin; gDenied = false; gJoinPersisted = false;   // remembered only once the host has really answered
  SetWindowTextA(gEdCode, pin.c_str());
}
static void joinFound(const usc::Found& f) {
  std::string pin = getText(gEdCode);
  if (pin.empty()) pin = savedPin(f.name);
  if (f.needsPin && pin.empty()) { gError = f.name + " asks for a code. Type the code shown on it in the box below, then press Join."; return; }
  joinWith(f.endpoints, f.name, "", pin);
}
static void joinTyped() {
  std::string typed = getText(gEdAddr), pin = getText(gEdCode), label = typed, a, p, n;
  if (usc::parseLink(typed, a, p, n)) { typed = a; if (!p.empty()) pin = p; label = n.empty() ? a : n; }
  std::vector<usc::Endpoint> cands;
  size_t s = 0;
  while (s <= typed.size()) {   // "192.168.1.5, 169.254.3.4" tries each and keeps the fastest
    size_t e = typed.find(',', s); if (e == std::string::npos) e = typed.size();
    usc::Endpoint ep;
    if (usc::Endpoint::parse(trim(typed.substr(s, e - s)), usc::kDefaultPort, ep)) cands.push_back(ep);
    s = e + 1;
  }
  if (cands.empty()) { gError = "Can't understand that address."; return; }
  joinWith(cands, label, typed, pin);
}
static void setTab(int t) {
  if (t == gTab) return;
  gTab = t; gScroll = 0; gTabStart = GetTickCount64();
  if (t == 2) scan();      // only looks for hosts; whatever is playing keeps playing
}
static void masterChanged() { if (gHost) gHost->setMaster(gMaster, gMuteAll); }
static void toast(const std::string& s) { gToast = s; gToastUntil = GetTickCount64() + 3500; }
static std::string linkText() {
  std::string ip = gLocalIps.empty() ? "0.0.0.0" : gLocalIps[0];
  std::string nm = gName.empty() ? computerName() : gName, enc;
  for (unsigned char c : nm) { if (isalnum(c)) enc += (char)c; else { char b[8]; snprintf(b, sizeof b, "%%%02X", c); enc += b; } }
  return "usc://" + ip + ":5810?" + (gRequirePin ? "pin=" + gPin + "&" : "") + "name=" + enc;
}

static void addFiles() {
  std::vector<char> buf(32768, 0);
  OPENFILENAMEA o{}; o.lStructSize = sizeof o; o.hwndOwner = gWnd; o.lpstrFile = buf.data(); o.nMaxFile = (DWORD)buf.size();
  o.lpstrFilter = "Audio\0*.mp3;*.m4a;*.aac;*.wav;*.wma;*.flac;*.ogg\0All files\0*.*\0";
  o.Flags = OFN_ALLOWMULTISELECT | OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
  if (!GetOpenFileNameA(&o)) return;
  std::string dir = buf.data(); const char* p = buf.data() + dir.size() + 1;
  auto title = [](std::string f) { size_t d = f.find_last_of('.'); if (d != std::string::npos) f.resize(d); size_t s = f.find_last_of("\\/"); return s == std::string::npos ? f : f.substr(s + 1); };
  if (!*p) gQueue.push_back({dir, title(dir)});
  else for (; *p; p += strlen(p) + 1) gQueue.push_back({dir + "\\" + p, title(p)});
}
static void addLink() {
  std::string u = trim(getText(gEdLink));
  if (u.compare(0, 4, "http") != 0) { gError = "Paste a link that starts with http."; return; }
  std::string t = u; size_t q = t.find('?'); if (q != std::string::npos) t.resize(q);
  size_t s = t.find_last_of('/'); if (s != std::string::npos) t = t.substr(s + 1);
  size_t d = t.find_last_of('.'); if (d != std::string::npos) t.resize(d);
  gQueue.push_back({u, t.empty() ? u : t}); SetWindowTextA(gEdLink, ""); gShowLink = false;
}
static void playSongs() {
  gError.clear();
  if (songsOn()) { stopSongs(); return; }
  if (gJoined) { gError = "This PC is listening to " + gJoinName + ". Leave it first."; return; }
  if (gSharing) { gError = "Stop sharing first. Songs and live sound use the same speakers."; return; }
  if (gQueue.empty()) { gError = "Add a song first."; return; }
  if (!gHost) startHost();
  if (!gHost) return;
  gSongs.reset(new SongPlayer(*gHost));
  gSongs->start(gQueue, gSongsHere);
}
static void stopEverything() {
  if (gJoined) leave(true);
  stopSongs(); stopShare();
}

// ------------------------------------------------------------------ pages
static int minHealth() { int h = 101; for (auto& p : gPeers) if (p.hasStatus) h = min(h, p.st.health); return h == 101 ? -1 : h; }
static int hostBits() { return anyOn() ? ((q24 && gHost && gHost->active24()) ? 24 : 16) : 0; }

static bool gWantEdit[4];   // addr, code, name, link
static void wantEdit(int which, float x, float y, float w);

// A four-point star that turns, pulses and twinkles.
static void sparkle(float cx, float cy, float size) {
  if (gDry) return;
  double t = GetTickCount64() / 1000.0; float pulse = 0.5f + 0.5f * (float)sin(t * 2.6), tw = 0.5f + 0.5f * (float)sin(t * 5.1 + 1);
  float haloR = size * (0.62f + 0.38f * pulse);
  GraphicsPath hp; hp.AddEllipse(cx - haloR, cy - haloR, haloR * 2, haloR * 2);
  PathGradientBrush hb(&hp); hb.SetCenterColor(col(WHITE, (int)(80 + 60 * pulse))); Color sur = col(WHITE, 0); int n = 1; hb.SetSurroundColors(&sur, &n); G->FillPath(&hb, &hp);
  float outer = size * (0.30f + 0.06f * pulse), inner = outer * 0.26f, rot = (float)(t * 0.9);
  PointF pts[8];
  for (int i = 0; i < 8; i++) { float a = rot + i * 3.14159265f / 4 - 3.14159265f / 2, r = (i % 2 == 0) ? outer : inner; pts[i] = PointF(cx + cosf(a) * r, cy + sinf(a) * r); }
  SolidBrush sb(col(WHITE, (int)(210 + 45 * tw))); G->FillPolygon(&sb, pts, 8);
}

static void songsCard() {
  card([&](float y) {
    float t = y, x = kLeft + 18;
    t += heading("Songs", t);
    if (gQueue.empty()) t += caption("Nothing queued. Add a link to a song, or pick files from this PC.", t);
    for (int i = 0; i < (int)gQueue.size() && i < 12; i++) {
      bool now = songsOn() && gSongs->current() == i;
      std::string s = (now ? "Playing: " : num(i + 1) + ".  ") + gQueue[i].title;
      while (s.size() > 48) s.resize(s.size() - 1);
      text(s, x, t, 13, now ? WHITE : MUTED, now); t += 20;
    }
    t += 6;
    float bx = x;
    bx += pill("Add link", bx, t, [] { gShowLink = !gShowLink; }, false, true) + 8;
    bx += pill("Add files", bx, t, [] { addFiles(); }, false, true) + 8;
    if (!gQueue.empty() && !songsOn()) pill("Clear", bx, t, [] { gQueue.clear(); }, false, true);
    t += 36;
    if (gShowLink) {
      fillR(x, t, kCardW - 36 - 70, 34, 17, FIELD); strokeR(x, t, kCardW - 36 - 70, 34, 17, CARDLINE);
      wantEdit(3, x, t, kCardW - 36 - 70);
      pill("Add", x + kCardW - 36 - 62, t, [] { addLink(); }, true, true, INK, true, 62);
      t += 44;
    }
    float bw = pill(songsOn() ? "Stop songs" : "Play songs", x, t, [] { playSongs(); }, true, false, songsOn() ? CORAL : INK, true);
    if (songsOn()) pill("Skip", x + bw + 10, t, [] { if (gSongs) gSongs->skip(); }, false, false);
    t += 48;
    t += caption("This PC plays the songs too, a moment after sending them, so it stays in step with the speakers. You can turn that off in Settings.", t);
    if (gSongs && !gSongs->error().empty()) t += caption(gSongs->error(), t, CORAL);
    return t - y;
  });
}

static void pagePlay() {
  int h = minHealth();
  char sub[96]; snprintf(sub, sizeof sub, "%d speaker%s plus this PC", (int)gPeers.size(), gPeers.size() == 1 ? "" : "s");
  char rt[40]; snprintf(rt, sizeof rt, "Delay %.0f ms", gHost ? gHost->bufferMs() : 0.0);
  colsBegin(); colUse(0);
  banner("Sync health", h < 0 ? "--" : num(h), healthWord(h), sub, !gPeers.empty(), hostBits(), rt, hostTitle());
  if (gJoined) {
    card([&](float y) {
      float t = y;
      t += heading("Listening", t);
      t += caption("This PC is listening to " + gJoinName + ". Leave to share this PC's sound.", t);
      pill("Leave", kLeft + 18, t + 4, [] { leave(true); }, false, false, CORAL);
      return t + 46 - y;
    });
    colsEnd();
    return;
  }
  card([&](float y) {
    float t = y;
    sparkle(kLeft + kCardW / 2, t + 36, 78); t += 78;
    textC("Your sound, everywhere", kLeft + kCardW / 2, t, 12, MUTED); t += 22;
    t += para(gShareKind == 2 ? "Send what comes into this PC's audio input." : gShareKind == 1 ? "Send one app, and keep the rest of this PC to yourself." : "Send everything this PC plays to every speaker at once.", kLeft + 22, t, kCardW - 44, 19, WHITE, true, 255, true) + 6;
    float cw = measure("This PC", 12, true) + 24 + measure(gShareKind == 1 && gAppPid ? gAppName : "One app", 12, true) + 24 + measure("Line-in", 12, true) + 24 + 12;
    float x = kLeft + (kCardW - cw) / 2;
    x += chip("This PC", x, t, gShareKind == 0, [] { if (!anyOn()) gShareKind = 0; }) + 6;
    x += chip(gShareKind == 1 && gAppPid ? gAppName : "One app", x, t, gShareKind == 1, [] {
      if (anyOn()) return;
      auto apps = listApps();
      HMENU m = CreatePopupMenu();
      for (size_t i = 0; i < apps.size() && i < 60; i++) AppendMenuW(m, MF_STRING, 5000 + (UINT)i, W(apps[i].second).c_str());
      if (apps.empty()) AppendMenuW(m, MF_STRING | MF_GRAYED, 1, L"No apps with windows found");
      POINT p; GetCursorPos(&p);
      int c = TrackPopupMenu(m, TPM_RETURNCMD | TPM_NONOTIFY, p.x, p.y, 0, gWnd, nullptr);
      DestroyMenu(m);
      if (c >= 5000 && (size_t)(c - 5000) < apps.size()) { gAppPid = apps[c - 5000].first; gAppName = apps[c - 5000].second; gShareKind = 1; }
    }) + 6;
    chip("Line-in", x, t, gShareKind == 2, [] { if (!anyOn()) gShareKind = 2; });
    t += 40;
    if (gSharing) glowRing(kLeft + 18, t, kCardW - 36, 38);
    pill(gSharing ? "Stop sharing" : "Start sharing", kLeft + 18, t, [] { if (gSharing) stopShare(); else startShare(); }, true, false, gSharing ? CORAL : INK, gHost != nullptr, kCardW - 36);
    t += 48;
    if (gSharing) {
      bool hearing = gCap && gCap->peak() > 0.0005;
      t += captionC(hearing ? "Sending now. Speakers play it a moment after this PC does." : "Nothing is playing yet. Start something on this PC.", t, hearing ? MINT : AMBER);
    } else {
      t += captionC(gShareKind == 2 ? "Plug a cable into the line-in socket or a USB audio adapter. It uses the default recording device." : gShareKind == 1 ? "Sends only the chosen app (needs Windows 11 or a recent Windows 10)." : "Sends everything this PC plays.", t);
    }
    t += captionC("Windows can't delay or mute this PC's own speakers without a driver, so this PC plays instantly and the speakers play a few tens of milliseconds later. Turn this PC's volume down, or listen on the other speakers only.", t, DIM);
    if (!gError.empty()) t += captionC(gError, t, CORAL);
    return t - y;
  });
  colUse(1);
  songsCard();
  colsEnd();
}

static void devCard(usc::Peer p) {
  card([&](float y) {
    float t = y, x = kLeft + 18;
    std::string name = !p.s.name.empty() ? p.s.name : (p.st.name.empty() ? "Speaker" : p.st.name);
    if (!gDry) { SolidBrush b(col(p.hasStatus ? healthColor(p.st.health) : MINT)); G->FillEllipse(&b, x, t + 7, 9.f, 9.f); }
    text(name, x + 18, t, 19, WHITE, false, 255, true);
    if (p.hasStatus && !p.st.link.empty()) {
      float w = measure(name, 19, false, true);
      float lw = measure(p.st.link, 11, true) + 18;
      fillR(x + 18 + w + 10, t + 2, lw, 20, 10, p.st.link == "Wi-Fi" ? MUTED : MINT, 36);
      text(p.st.link, x + 18 + w + 19, t + 5, 11, p.st.link == "Wi-Fi" ? MUTED : MINT, true);
    }
    t += 36;
    std::string id = p.id;
    slider(x, t, 270, p.s.volume, 0, 100, WHITE, [id](double v) { if (gHost) gHost->edit(id, [&](usc::DeviceSettings& s) { s.volume = (int)v; }); });
    text(num(p.s.volume), x + 286, t + 1, 13, WHITE, true);
    pill(p.s.mute ? "Muted" : "Mute", x + 330, t - 3, [id] { if (gHost) gHost->edit(id, [&](usc::DeviceSettings& s) { s.mute = !s.mute; }); }, p.s.mute, true, p.s.mute ? CORAL : INK);
    t += 36;
    float cx = x;
    text("Zone", cx, t + 4, 12, MUTED); cx += 70;
    const char* zn[3] = {"Main", "Second", "Third"};
    for (int i = 0; i < 3; i++) cx += chip(zn[i], cx, t, p.s.zone == i, [id, i] { if (gHost) gHost->edit(id, [&](usc::DeviceSettings& s) { s.zone = i; }); }) + 6;
    t += 34;
    cx = x; text("Channel", cx, t + 4, 12, MUTED); cx += 70;
    const char* ch[4] = {"Stereo", "Left", "Right", "Mono"};
    for (int i = 0; i < 4; i++) cx += chip(ch[i], cx, t, p.s.channel == i, [id, i] { if (gHost) gHost->edit(id, [&](usc::DeviceSettings& s) { s.channel = i; }); }) + 6;
    t += 34;
    text("Offset", x, t + 4, 12, MUTED);
    float ox = x + 70;
    ox += pill("Earlier", ox, t, [id] { if (gHost) gHost->edit(id, [&](usc::DeviceSettings& s) { s.trimMs = max(-300.0, s.trimMs - 2); }); }, false, true) + 8;
    char b[32]; snprintf(b, sizeof b, "%+.0f ms", p.s.trimMs);
    text(b, ox, t + 5, 13, WHITE, true); ox += 62;
    pill("Later", ox, t, [id] { if (gHost) gHost->edit(id, [&](usc::DeviceSettings& s) { s.trimMs = min(300.0, s.trimMs + 2); }); }, false, true);
    t += 34;
    text("Bluetooth", x, t + 4, 12, MUTED);
    ox = x + 70;
    ox += pill("-10", ox, t, [id] { if (gHost) gHost->edit(id, [&](usc::DeviceSettings& s) { s.extraMs = max(0, s.extraMs - 10); }); }, false, true) + 8;
    snprintf(b, sizeof b, "%d ms", p.s.extraMs);
    text(b, ox, t + 5, 13, WHITE, true); ox += 62;
    pill("+10", ox, t, [id] { if (gHost) gHost->edit(id, [&](usc::DeviceSettings& s) { s.extraMs = min(2000, s.extraMs + 10); }); }, false, true);
    t += 34;
    if (p.hasStatus) {
      char s[160]; snprintf(s, sizeof s, "Health %d. Network %.1f ms, speaker %.0f ms, lost %d, late %d", p.st.health, p.st.rttMaxMs, p.st.latencyMs, p.st.lost, p.st.late);
      t += caption(s, t);
    }
    return t - y;
  });
}

static void pageSpeakers() {
  colsBegin(); colUse(0);
  card([&](float y) {
    float t = y, x = kLeft + 18;
    std::string link = linkText();
    if (link != gQrText) { gQrText = link; gQr = qr::encode(link); }
    text("JOIN CODE", x, t + 2, 10, MUTED, true); t += 24;
    if (gRequirePin) text(gPin, x, t, 54, WHITE, false, 255, true); else text("Open", x, t + 4, 40, WHITE, false, 255, true);
    float qy = y;
    // the picture: scan it with the other device's camera
    if (!gQr.empty() && !gDry) {
      float side = 132, qx = kLeft + kCardW - 18 - side, mod = (side - 16) / (float)gQr.size();
      fillR(qx, qy, side, side, 14, WHITE);
      SolidBrush dark(col(0x000000));
      for (size_t r = 0; r < gQr.size(); r++) for (size_t c = 0; c < gQr.size(); c++) if (gQr[r][c]) G->FillRectangle(&dark, qx + 8 + c * mod, qy + 8 + r * mod, mod + 0.6f, mod + 0.6f);
    }
    t += 80;
    float cw = kCardW - 36 - 150;
    t += para(gRequirePin ? "Type it on the other device, or scan the picture." : "Anyone on this network can join.", x, t, cw, 12, MUTED) + 4;
    t = max(t, y + 146);
    float bx = x;
    bx += pill(gRequirePin ? "Code off" : "Code on", bx, t, [] { gRequirePin = !gRequirePin; iniBool("host", "requirePin", gRequirePin); if (gHost) gHost->setPin(gRequirePin ? gPin : ""); }, false, true) + 8;
    if (gRequirePin) pill("New code", bx, t, [] { char b[8]; snprintf(b, sizeof b, "%04d", (int)(GetTickCount64() * 2654435761u % 10000)); gPin = b; iniSet("host", "pin", gPin); if (gHost) gHost->setPin(gPin); }, false, true);
    t += 36;
    for (auto& ip : gLocalIps) { text("usc://" + ip + ":5810", x, t, 11, DIM); t += 16; }
    return t - y;
  });
  card([&](float y) {
    float t = y, x = kLeft + 18;
    text("All speakers", x, t, 20, WHITE, false, 255, true);
    pill(gMuteAll ? "Muted" : "Mute all", kLeft + kCardW - 18 - 84, t - 1, [] { gMuteAll = !gMuteAll; masterChanged(); }, gMuteAll, true, gMuteAll ? CORAL : INK);
    t += 34;
    slider(x, t, 330, gMaster, 0, 100, WHITE, [](double v) { gMaster = (int)v; masterChanged(); });
    text(num(gMaster), x + 350, t + 1, 14, WHITE, true);
    t += 30;
    t += caption("Shortcuts anywhere on this PC: Control + Alt + Up / Down changes volume, Control + Alt + M mutes.", t);
    return t - y;
  });
  card([&](float y) {
    float t = y, x = kLeft + 18;
    t += heading("Zones", t);
    t += caption("Group speakers into rooms. Each zone can play songs, live sound, or whichever is on.", t);
    const char* zn[3] = {"Main", "Second", "Third"}; const char* zs[3] = {"Auto", "Songs", "Live"};
    for (int z = 0; z < 3; z++) {
      text(zn[z], x, t + 4, 14, WHITE, true);
      float cx = kLeft + kCardW - 18 - (measure("Auto", 12, true) + 24 + measure("Songs", 12, true) + 24 + measure("Live", 12, true) + 24 + 12);
      for (int s = 0; s < 3; s++) cx += chip(zs[s], cx, t, gZoneSrc[z] == s, [z, s] { gZoneSrc[z] = s; iniSet("zones", ("z" + num(z)).c_str(), num(s)); if (gHost) gHost->setZoneSource(z, s); }) + 6;
      t += 36;
    }
    return t - y;
  });
  colUse(1);
  for (auto& p : gPeers) devCard(p);
  if (gPeers.empty()) card([&](float y) { return caption("No speakers yet. Open Sora on another device and join with the code above.", y); });
  colsEnd();
}

static void pageListen() {
  bool hasList = false;
  colsBegin(); colUse(0);
  if (gJoined && gListener) {
    auto s = gListener->stats();
    char sub[96]; snprintf(sub, sizeof sub, s.reachable ? (s.link.empty() ? "Connecting" : "via %s") : "No reply yet", s.link.c_str());
    banner("Listening", s.connected ? num(s.health) : "--", s.connected ? healthWord(s.health) : (s.denied ? "Wrong code" : "Waiting"), std::string(sub) + "\n" + gJoinName, s.connected, s.connected ? gListener->bits() : 0, s.connected ? "Connected" : "", s.nowPlaying);
    colUse(1);
    card([&](float y) {
      float t = y;
      if (s.reachable) {
        char b[200]; snprintf(b, sizeof b, "Network %.2f ms, speaker %.1f ms, lost %d, late %d", s.rttMs, s.latencyMs, s.lost, s.late);
        t += caption(b, t);
        if (s.repaired > 0) t += caption("Repaired " + num(s.repaired) + " lost packets.", t, MINT);
        const char* chn[4] = {"stereo", "left", "right", "mono"};
        std::string v = std::string("Set by the host: volume ") + (s.mute ? "muted" : num(s.volume)) + ", channel " + chn[min(3, s.channel)] + (s.extraMs > 0 ? ", Bluetooth delay " + num(s.extraMs) + " ms." : ".");
        t += caption(v, t);
        if (s.switches > 0) t += caption("Moved between Wi-Fi and cable " + num(s.switches) + " time(s) automatically.", t);
      } else t += caption("No reply yet. Allow Sora through the Windows firewall on Private networks, and make sure the host is open.", t, AMBER);
      if (s.denied) {
        t += caption("This host needs a code and the one given was not right. Type the code shown on the host, then try again.", t, CORAL);
        float x0 = kLeft + 18;
        fillR(x0, t, kCardW - 36 - 94, 38, 19, FIELD); strokeR(x0, t, kCardW - 36 - 94, 38, 19, CARDLINE); wantEdit(1, x0, t, kCardW - 36 - 94);
        pill("Try again", x0 + kCardW - 36 - 84, t, [] { joinWith(gJoinCands, gJoinName, gJoinAddr, getText(gEdCode)); }, true, false, INK, true, 84);
        t += 50;
      }
      if (!gDesc.empty()) t += caption(gDesc, t, DIM);
      float x = kLeft + 18;
      text("Offset", x, t + 4, 12, MUTED);
      float ox = x + 60;
      ox += pill("Earlier", ox, t, [] { if (gListener) gListener->rx.addTrim(-2); }, false, true) + 8;
      char b[32]; snprintf(b, sizeof b, "%+.0f ms", gListener->rx.trimMs());
      text(b, ox, t + 5, 13, WHITE, true); ox += 64;
      pill("Later", ox, t, [] { if (gListener) gListener->rx.addTrim(2); }, false, true);
      t += 42;
      pill("Leave", x, t, [] { leave(true); }, false, false, CORAL);
      t += 48;
      return t - y;
    });
  } else {
    hasList = true;
    std::vector<usc::Found> found; { std::lock_guard<std::mutex> g(gFoundMx); found = gFound; }
    banner("Hosts nearby", "--", "Looking", gHost && anyOn() ? "Still sharing. Pressing Join ends it." : "The other device needs Sora open.", false, 0, "", "", false);
    card([&](float y) {
      float t = y;
      if (found.empty()) t += caption("Nobody found yet.", t);
      for (auto& f : found) {
        fillR(kLeft + 16, t, kCardW - 32, 44, 22, FIELD);
        text(f.name, kLeft + 34, t + 12, 14, WHITE, true);
        usc::Found ff = f;
        pill("Join", kLeft + kCardW - 16 - 72, t + 7, [ff] { joinFound(ff); }, true, true, INK, true, 60);
        t += 50;
      }
      return max(t - y, 28.f);
    });
    colUse(1);
    card([&](float y) {
      float t = y, x = kLeft + 18;
      t += heading("Join by code", t);
      fillR(x, t, kCardW - 36, 38, 19, FIELD); strokeR(x, t, kCardW - 36, 38, 19, CARDLINE); wantEdit(1, x, t, kCardW - 36);
      t += 48;
      fillR(x, t, kCardW - 36 - 84, 38, 19, FIELD); strokeR(x, t, kCardW - 36 - 84, 38, 19, CARDLINE); wantEdit(0, x, t, kCardW - 36 - 84);
      pill("Join", x + kCardW - 36 - 74, t, [] { joinTyped(); }, true, false, INK, true, 74);
      t += 50;
      t += caption("If Wi-Fi and a cable both connect the devices, the faster one is used, and it switches by itself if one drops.", t, DIM);
      return t - y;
    });
  }
  (void)hasList; colsEnd();
  if (!gError.empty()) card([&](float y) { return caption(gError, y, CORAL); });
}

static void toggleRow(float& t, const std::string& label, const std::string& note, bool on, std::function<void()> fn) {
  float x = kLeft + 18;
  text(label, x, t + 3, 14, WHITE); toggle(kLeft + kCardW - 18 - 42, t, on, std::move(fn)); t += 32;
  if (!note.empty()) t += caption(note, t, DIM);
  t += 6;
}

static void pageSettings() {
  colsBegin(); colUse(0);
  card([&](float y) {
    float t = y, x = kLeft + 18;
    t += heading("How tight", t);
    const char* nm[3] = {"Lowest", "Safe", "Extra safe"}; int mg[3] = {12, 25, 80};
    for (int i = 0; i < 3; i++) x += chip(nm[i], x, t, gMargin == mg[i], [i, mg] { gMargin = mg[i]; iniSet("host", "margin", num(gMargin)); if (gHost) gHost->setNet(gMargin); }) + 6;
    if (gHost) { char b[24]; snprintf(b, sizeof b, "%.0f ms", gHost->bufferMs()); textR(b, kLeft + kCardW - 18, t + 4, 14, WHITE, true); }
    t += 36;
    t += caption("Lowest is the least delay. Safe and Extra safe leave room for a busy network.", t);
    return t - y;
  });
  card([&](float y) {
    float t = y;
    toggleRow(t, "Start at login", "", gAutoStart, [] { setAutoStart(!gAutoStart); });
    toggleRow(t, "Rejoin last host", "", gAutoJoin, [] { gAutoJoin = !gAutoJoin; iniBool("app", "autoJoin", gAutoJoin); });
    return t - y - 6;
  });
  card([&](float y) {
    float t = y;
    t += heading("Audio quality", t);
    toggleRow(t, "Smooth over lost packets", "If a packet is lost, fade through the gap instead of cutting to silence. Plays on this PC.", qConceal, [] { qConceal = !qConceal; iniBool("quality", "conceal", qConceal); applyQuality(); });
    toggleRow(t, "Repair lost packets", "Sends a small repair packet after every four, so one lost packet can be rebuilt. About 25% more network traffic.", qRepair, [] { qRepair = !qRepair; iniBool("quality", "repair", qRepair); applyQuality(); });
    bool forced = q24 && gHost && anyOn() && !gHost->active24();
    toggleRow(t, "24-bit audio", forced ? "On, but a connected speaker cannot play 24-bit yet, so everyone is getting 16-bit. It switches back by itself when that speaker leaves."
                                        : "Cleaner quiet sound. About 50% more network traffic. A speaker that cannot play it makes everyone fall back to 16-bit.", q24, [] { q24 = !q24; iniBool("quality", "bit24", q24); applyQuality(); });
    toggleRow(t, "Automatic delay", "Adds a little delay when speakers report late or lost audio, and removes it again after a calm half minute.", qAdaptive, [] { qAdaptive = !qAdaptive; iniBool("quality", "adaptive", qAdaptive); applyQuality(); });
    toggleRow(t, "Say song names aloud", "When listening, speak the title each time the host changes song.", gSpeak, [] { gSpeak = !gSpeak; iniBool("quality", "speak", gSpeak); });
    toggleRow(t, "Play songs on this PC too", "When this PC is the host, it plays songs a moment after sending them, in step with the speakers.", gSongsHere, [] { gSongsHere = !gSongsHere; iniBool("quality", "songsHere", gSongsHere); });
    return t - y - 6;
  });
  colUse(1);
  card([&](float y) {
    float t = y;
    t += heading("Lowest delay speaker mode", t);
    float x = kLeft + 18;
    text("Use the speaker exclusively", x, t + 3, 14, WHITE);
    toggle(kLeft + kCardW - 18 - 42, t, gExclusive, [] { if (!gJoined) { gExclusive = !gExclusive; iniBool("app", "exclusive", gExclusive); } });
    t += 34;
    t += caption("Talks straight to the sound card with the smallest buffer. Other apps go quiet on that speaker while you are listening. Leave gives the speaker back. Change it before you join.", t, DIM);
    return t - y;
  });
  card([&](float y) {
    float t = y, x = kLeft + 18;
    t += heading("This PC", t);
    t += caption("The name other devices see. Closing the window keeps Sora running in the notification area; right-click its icon there to quit.", t);
    fillR(x, t, kCardW - 36 - 84, 38, 19, FIELD); strokeR(x, t, kCardW - 36 - 84, 38, 19, CARDLINE); wantEdit(2, x, t, kCardW - 36 - 84);
    pill("Save", x + kCardW - 36 - 74, t, [] {
      std::string n = trim(getText(gEdName)); if (n.empty()) return;
      gName = n; iniSet("app", "name", n); restartHost(); toast("Name saved");
    }, true, false, INK, true, 74);
    t += 48;
    pill(gFullscreen ? "Leave full screen" : "Full screen  (F11)", x, t, [] { PostMessageA(gWnd, WM_KEYDOWN, VK_F11, 0); }, false, true);
    t += 36;
    return t - y;
  });
  colsEnd();
}

// ------------------------------------------------------------------ onboarding
static void onboarding(float w, float h) {
  { LinearGradientBrush br(PointF(0, 0), PointF(0, h), col(0x040B14), col(0x2A5580)); Color cs[3] = {col(0x040B14), col(0x0D2640), col(0x2A5580)}; REAL ps[3] = {0, 0.55f, 1};
    br.SetInterpolationColors(cs, ps, 3); G->FillRectangle(&br, 0.f, 0.f, w, h); }
  { GraphicsPath p; p.AddEllipse(w / 2 - 330, h - 120, 660.f, 460.f); PathGradientBrush pb(&p); pb.SetCenterColor(col(0xD6E8F5, 210)); Color sur = col(0xD6E8F5, 0); int n = 1; pb.SetSurroundColors(&sur, &n); G->FillPath(&pb, &p); }
  if (gOnbStep == 0) {
    textC("Your music, in perfect", w / 2, 70, 34, WHITE, false, 255, true); textC("sync, everywhere", w / 2, 110, 34, WHITE, false, 255, true);
    textC("One song, every speaker, all at the same moment.", w / 2, 164, 14, WHITE, false, 190);
    if (gLogo) G->DrawImage(gLogo, w / 2 - 44, h / 2 - 70, 88.f, 88.f);
    textC("Sora", w / 2, h / 2 + 34, 40, WHITE, false, 255, true);
    gHits.clear();
    pill("Get started", 32, h - 120, [] { gOnbStep = 1; }, true, false, INK, true, w - 64);
    textC("Sound is more than a speaker", w / 2, h - 66, 13, 0x16324F, false, 255);
  } else {
    textC("What should we call", w / 2, 120, 32, WHITE, false, 255, true); textC("this PC?", w / 2, 158, 32, WHITE, false, 255, true);
    textC("This name is shown to everyone you connect with.", w / 2, 210, 14, WHITE, false, 190);
    fillR(32, 270, w - 64, 44, 22, 0x000000, 90); strokeR(32, 270, w - 64, 44, 22, WHITE, 90);
    wantEdit(2, 32, 270, w - 64);
    pill("Continue", 32, h - 120, [] {
      std::string n = trim(getText(gEdName)); if (n.empty()) n = computerName();
      gName = n; iniSet("app", "name", n); gOnboarded = true; iniSet("app", "onboarded", "1"); gOnbStep = 0; startHost();
    }, true, false, INK, true, w - 64);
    pill("Back", 32, h - 70, [] { gOnbStep = 0; }, false, true);
  }
}

// ------------------------------------------------------------------ paint
static Bitmap* grainBmp() {
  static Bitmap* b = nullptr;
  if (b) return b;
  b = new Bitmap(160, 160, PixelFormat32bppARGB);
  unsigned s = 12345;
  for (int y = 0; y < 160; y++) for (int x = 0; x < 160; x++) {
    s = s * 1664525u + 1013904223u; int v = (s >> 16) & 255, a = (s >> 8) & 31;
    b->SetPixel(x, y, v > 127 ? Color(a, 255, 255, 255) : Color(a, 0, 0, 0));
  }
  return b;
}

struct EditPlace { int x = -1, y = -1, w = 0; bool shown = false; };
static EditPlace gEditPl[4];
static float gEditScroll = 0;
static void wantEdit(int which, float x, float y, float w) {
  if (gDry) return;
  float syy = gFixedLayer || gEditScroll < 0 ? 0 : gEditScroll;
  if (gOnboarded && (gWide ? (y - syy < 4 || y - syy + 40 > gH - 4) : (y - syy < 64 || y - syy + 40 > gH - 84))) return;   // scrolled under the header or the nav bar
  gWantEdit[which] = true;
  HWND hw = which == 0 ? gEdAddr : which == 1 ? gEdCode : which == 2 ? gEdName : gEdLink;
  float sy = gFixedLayer || gEditScroll < 0 ? 0 : gEditScroll;
  int px = (int)((x + 16) * gScale), py = (int)((y + 9 - sy) * gScale), pw = (int)((w - 32) * gScale), ph = (int)(20 * gScale);
  EditPlace& e = gEditPl[which];
  if (e.x != px || e.y != py || e.w != pw) { MoveWindow(hw, px, py, pw, ph, FALSE); e.x = px; e.y = py; e.w = pw; }
  if (!e.shown) { ShowWindow(hw, SW_SHOWNA); e.shown = true; }
}

static void tabIcon(int i, float cx, float cy, unsigned rgb) {
  if (gDry) return;
  Pen p(col(rgb), 1.7f); p.SetLineJoin(LineJoinRound); p.SetStartCap(LineCapRound); p.SetEndCap(LineCapRound);
  SolidBrush b(col(rgb));
  if (i == 0) { PointF t[3] = {PointF(cx - 4, cy - 7), PointF(cx - 4, cy + 7), PointF(cx + 7, cy)}; G->DrawPolygon(&p, t, 3); }
  else if (i == 1) { G->DrawRectangle(&p, cx - 5, cy - 8, 10.f, 16.f); G->DrawEllipse(&p, cx - 2.5f, cy + 1.5f, 5.f, 5.f); G->FillEllipse(&b, cx - 1.2f, cy - 5.2f, 2.4f, 2.4f); }
  else if (i == 2) { G->FillEllipse(&b, cx - 1.8f, cy - 1.8f, 3.6f, 3.6f); for (float r : {5.f, 9.f}) { G->DrawArc(&p, cx - r, cy - r, 2 * r, 2 * r, -45.f, 90.f); G->DrawArc(&p, cx - r, cy - r, 2 * r, 2 * r, 135.f, 90.f); } }
  else { for (int k = 0; k < 3; k++) { float y = cy - 6 + k * 6, kx = cx + (k == 0 ? -3.f : k == 1 ? 4.f : -1.f); G->DrawLine(&p, cx - 8, y, cx + 8, y); G->FillEllipse(&b, kx - 2.5f, y - 2.5f, 5.f, 5.f); } }
}
static const char* kTabNames[4] = {"Play", "Speakers", "Listen", "Settings"};

static void drawNav(float colX, float colW, float h) {
  gFixedLayer = true;
  { LinearGradientBrush sc(PointF(0, h - 130), PointF(0, h), col(0x000000, 0), col(0x000000, 235)); G->FillRectangle(&sc, colX, h - 130, colW, 130.f); }
  float barH = 54, y = h - barH - 16, barW = colW - 32 - 64, x0 = colX + 16;
  fillR(x0, y, barW, barH, 27, 0x12171D, 235); strokeR(x0, y, barW, barH, 27, 0x2A323B);
  float slot = barW / 4;
  { float target = x0 + slot * gTab + 6; if (gNavX < 0) gNavX = target; gNavX += (target - gNavX) * 0.22f; fillR(gNavX, y + 6, slot - 12, barH - 12, 21, 0x2B333C); }
  for (int i = 0; i < 4; i++) {
    float cx = x0 + slot * i + slot / 2; bool sel = gTab == i;
    if (!sel && isHover(x0 + slot * i + 6, y + 6, slot - 12, barH - 12)) fillR(x0 + slot * i + 6, y + 6, slot - 12, barH - 12, 21, WHITE, 18);
    textC(kTabNames[i], cx, y + 18, 13, sel ? WHITE : MUTED, sel);
    addHit(x0 + slot * i, y, slot, barH, [i] { setTab(i); });
  }
  float cx = colX + colW - 16 - 54; bool on = anyOn() || gJoined;
  if (!gDry) {
    if (on) { double ph = fmod(GetTickCount64() / 1500.0, 1.0); float g = (float)ph * 14; Pen pn(col(WHITE, (int)(200 * (1 - ph))), 2.f); G->DrawEllipse(&pn, cx - g, y - g, 54 + g * 2, 54 + g * 2); }
    fillR(cx, y, 54, 54, 27, on ? WHITE : 0x12171D, on ? 255 : 235); if (!on) strokeR(cx, y, 54, 54, 27, 0x2A323B);
    if (on) fillR(cx + 19, y + 19, 16, 16, 3, 0x000000);
    else { double t = GetTickCount64() / 1000.0; for (int i = 0; i < 4; i++) { float bh = 8 + (float)(6 * (1 + sin(t * 3 + i * 1.3))); fillR(cx + 16 + i * 6, y + 27 - bh / 2, 3, bh, 1.5f, 0x8E99A6); } }
  }
  if (on) addHit(cx, y, 54, 54, [] { stopEverything(); });
  gFixedLayer = false;
}

// Wide screens: a sidebar on the left with the logo, the pages, the join code and the share button.
static void sidebar(float h) {
  gFixedLayer = true;
  const float x = 16, y = 16, w = 220, hh = h - 32;
  fillR(x, y, w, hh, 28, CARD); strokeR(x, y, w, hh, 28, CARDLINE);
  lockup(x + 20, y + 22, 40, 30);
  float ty = y + 104, ih = 46;
  { float target = ty + ih * gTab; if (gSideY < 0) gSideY = target; gSideY += (target - gSideY) * 0.22f;
    fillR(x + 12, gSideY, w - 24, 40, 20, WHITE, 34); strokeR(x + 12, gSideY, w - 24, 40, 20, WHITE, 70); }
  for (int i = 0; i < 4; i++) {
    bool sel = gTab == i; float iy = ty + ih * i;
    if (!sel && isHover(x + 12, iy, w - 24, 40)) fillR(x + 12, iy, w - 24, 40, 20, WHITE, 16);
    tabIcon(i, x + 36, iy + 20, sel ? WHITE : MUTED);
    text(kTabNames[i], x + 58, iy + 11, 14, sel ? WHITE : MUTED, sel);
    addHit(x + 12, iy, w - 24, 40, [i] { setTab(i); });
  }
  float by = y + hh - 176;
  text("JOIN CODE", x + 22, by, 10, DIM, true);
  text(gRequirePin ? gPin : "Open", x + 22, by + 16, 36, WHITE, false, 255, true);
  if (gJoined) pill("Leave", x + 16, by + 82, [] { leave(true); }, false, false, CORAL, true, w - 32);
  else {
    if (gSharing) glowRing(x + 16, by + 82, w - 32, 38);
    pill(gSharing ? "Stop sharing" : "Start sharing", x + 16, by + 82, [] { if (gSharing) stopShare(); else startShare(); }, true, false, gSharing ? CORAL : INK, gHost != nullptr, w - 32);
  }
  gFixedLayer = false;
}

// Very wide screens: a right column that always shows health, volume and the speakers, so the screen is never empty.
static void railPanel(float rx) {
  gFixedLayer = true;
  float oL = kLeft, oW = kCardW, oY = gCy; kLeft = rx; kCardW = 300; gCy = 16;
  if (gJoined && gListener) {
    auto s = gListener->stats();
    banner("Listening", s.connected ? num(s.health) : "--", s.connected ? healthWord(s.health) : "Waiting", gJoinName, s.connected, s.connected ? gListener->bits() : 0, "", s.nowPlaying, true, 176, false);
  } else {
    int h = minHealth(); char sub[64]; snprintf(sub, sizeof sub, "%d speaker%s", (int)gPeers.size(), gPeers.size() == 1 ? "" : "s");
    banner("Sync health", h < 0 ? "--" : num(h), healthWord(h), sub, !gPeers.empty(), hostBits(), "", hostTitle(), true, 176, false);
  }
  card([&](float y) {
    float t = y, x = kLeft + 18;
    t += heading("Volume", t);
    slider(x, t, 190, gMaster, 0, 100, WHITE, [](double v) { gMaster = (int)v; masterChanged(); });
    text(num(gMaster), x + 206, t + 1, 13, WHITE, true);
    t += 34;
    pill(gMuteAll ? "Muted" : "Mute all", x, t, [] { gMuteAll = !gMuteAll; masterChanged(); }, gMuteAll, true, gMuteAll ? CORAL : INK);
    return t + 28 - y;
  });
  card([&](float y) {
    float t = y, x = kLeft + 18;
    t += heading("Speakers", t);
    if (gPeers.empty()) t += caption("None connected yet. Share the join code and they appear here.", t);
    int n = 0;
    for (auto& p : gPeers) {
      if (n++ >= 7) break;
      std::string name = !p.s.name.empty() ? p.s.name : (p.st.name.empty() ? "Speaker" : p.st.name);
      if (!gDry) { SolidBrush b(col(p.hasStatus ? healthColor(p.st.health) : MINT, p.s.mute ? 90 : 255)); G->FillEllipse(&b, x, t + 6, 8.f, 8.f); }
      while (name.size() > 22) name.pop_back();
      text(name, x + 18, t + 1, 13, WHITE, true);
      if (p.hasStatus) textR(num(p.st.health), kLeft + kCardW - 18, t + 2, 12, MUTED);
      t += 26;
    }
    return t - y;
  });
  kLeft = oL; kCardW = oW; gCy = oY;
  gFixedLayer = false;
}

static void paintAll(Graphics& g, float w, float h) {
  G = &g; gDry = false; gHits.clear(); gW = w; gH = h;
  for (bool& b : gWantEdit) b = false;
  g.SetSmoothingMode(SmoothingModeAntiAlias); g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
  g.Clear(col(0x000000));
  if (!gOnboarded) {
    gWide = false; kLeft = 16; kCardW = w - 32;
    gFixedLayer = true; gEditScroll = 0;
    onboarding(w, h);
    { TextureBrush tb(grainBmp(), WrapModeTile); g.FillRectangle(&tb, 0.f, 0.f, w, h); }
  } else {
    gWide = w >= 900; bool railOn = gWide && w >= 1300; float colX = 0, colW = w;
    if (gWide) { gColX0 = 16 + 220 + 16; gColW = w - gColX0 - 16 - (railOn ? 316 : 0); }
    else { colW = min(w, 520.f); colX = (w - colW) / 2; gColX0 = colX + 16; gColW = colW - 32; }
    kLeft = gColX0; kCardW = gColW; gTwo = gWide && gColW >= 900;
    { GraphicsPath p; p.AddEllipse(w / 2 - 330, -250.f, 660.f, 480.f); PathGradientBrush pb(&p); pb.SetCenterColor(col(0x1B3550, 140)); Color sur = col(0x1B3550, 0); int n = 1; pb.SetSurroundColors(&sur, &n); g.FillPath(&pb, &p); }
    { GraphicsPath p; p.AddEllipse(w - 260, h - 220, 520.f, 460.f); PathGradientBrush pb(&p); pb.SetCenterColor(col(0x16324F, 90)); Color sur = col(0x16324F, 0); int n = 1; pb.SetSurroundColors(&sur, &n); g.FillPath(&pb, &p); }
    GraphicsState st = g.Save();
    g.TranslateTransform(0, -gScroll);
    gFixedLayer = false; gCy = gWide ? 24 : 100; gEditScroll = gScroll; gCardIdx = 0;
    if (gWide) {   // page title, slides in
      float k = (float)max(0.0, min(1.0, (GetTickCount64() - gTabStart) / 450.0)); k = 1 - (1 - k) * (1 - k) * (1 - k);
      float oA = gAlphaMul; gAlphaMul = k;
      text(kTabNames[gTab], kLeft + 4 + (1 - k) * -18, gCy, 40, WHITE, false, 255, true);
      text(gJoined ? "Listening mode" : "Host mode", kLeft + 6, gCy + 50, 13, DIM);
      gAlphaMul = oA; gCy += 84;
    }
    switch (gTab) { case 0: pagePlay(); break; case 1: pageSpeakers(); break; case 2: pageListen(); break; default: pageSettings(); }
    gContentH = gCy + (gWide ? 30 : 110);
    g.Restore(st);
    gFixedLayer = true; gEditScroll = 0;
    float toastCx;
    if (gWide) { sidebar(h); if (railOn) railPanel(w - 16 - 300); toastCx = gColX0 + gColW / 2; }
    else {
      // the name floats over the page; content slides under it and fades
      { LinearGradientBrush sc(PointF(0, 0), PointF(0, 110), col(0x000000, 240), col(0x000000, 0)); g.FillRectangle(&sc, colX, 0.f, colW, 110.f); }
      lockup(colX + 20, 16, 40, 30);
      drawNav(colX, colW, h);
      toastCx = colX + colW / 2;
    }
    // pop-up
    if (!gToast.empty() && GetTickCount64() < gToastUntil) {
      float tw = measure(gToast, 13, true) + 40, x = toastCx - tw / 2;
      float since = (float)(GetTickCount64() - (gToastUntil - 3500)) / 1000.f, ke = max(0.f, min(1.f, since / 0.35f)), kk = 1 - (1 - ke) * (1 - ke), off = (1 - kk) * -50;
      float left = (float)(gToastUntil - GetTickCount64()) / 1000.f, fade = left < 0.4f ? left / 0.4f : 1.f;
      float oldA = gAlphaMul; gAlphaMul = fade;
      fillR(x, 14 + off, tw, 38, 19, 0x1A2128, 245); strokeR(x, 14 + off, tw, 38, 19, 0x3A444F);
      text(gToast, x + 20, 24 + off, 13, WHITE, true); gAlphaMul = oldA;
    }
    { TextureBrush tb(grainBmp(), WrapModeTile); g.FillRectangle(&tb, 0.f, 0.f, w, h); }
  }
  // a soft ripple wherever you click
  { ULONGLONG now = GetTickCount64();
    for (size_t i = 0; i < gRipples.size();) {
      float e = (float)(now - gRipples[i].t0) / 520.f;
      if (e >= 1) { gRipples.erase(gRipples.begin() + i); continue; }
      float r = 6 + e * 44; Pen pn(col(WHITE, (int)(110 * (1 - e))), 2.f); g.DrawEllipse(&pn, gRipples[i].x - r, gRipples[i].y - r, r * 2, r * 2); i++;
    } }
  // hide native boxes this page does not use
  HWND hs[4] = {gEdAddr, gEdCode, gEdName, gEdLink};
  for (int i = 0; i < 4; i++) if (!gWantEdit[i] && gEditPl[i].shown) { ShowWindow(hs[i], SW_HIDE); gEditPl[i].shown = false; }
}

static void doPaint(HWND h) {
  PAINTSTRUCT ps; HDC hdc = BeginPaint(h, &ps);
  RECT rc; GetClientRect(h, &rc);
  int cw = rc.right, ch = rc.bottom;
  if (cw > 0 && ch > 0) {
    static Bitmap* bmp = nullptr; static int bw = 0, bh = 0;
    if (!bmp || bw != cw || bh != ch) { delete bmp; bmp = new Bitmap(cw, ch, PixelFormat32bppPARGB); bw = cw; bh = ch; }
    { Graphics g(bmp); g.SetCompositingQuality(CompositingQualityHighSpeed); g.ScaleTransform(gScale, gScale); paintAll(g, cw / gScale, ch / gScale); }
    Graphics out(hdc);
    out.SetCompositingMode(CompositingModeSourceCopy);
    out.DrawImage(bmp, 0, 0);
  }
  EndPaint(h, &ps);
}

// ------------------------------------------------------------------ periodic work
static float levelNow() {
  if (gJoined && gListener) return (float)gListener->rx.peak();
  if (songsOn()) return (float)gSongs->peak();
  if (gSharing && gCap) return (float)gCap->peak();
  return 0;
}
static void refreshStatus() {
  gTick++;
  if (gHost) {
    gPeers = gHost->peers();
    if (gTick % 4 == 0 && gHost->takeDirty()) saveDevices();
    gHost->setSongsActive(songsOn());
    gHost->setNowPlaying(hostTitle());
  } else gPeers.clear();
  if (gSongs && !gSongs->running() && !gSongs->error().empty() && gTick % 4 == 0) {}   // the error stays visible until the next play
  if (gTick % 20 == 0) gLocalIps = localIps();
  int bitsNow = 0;
  if (gJoined && gListener) {
    if (gOut && gOut->failed()) {   // speaker changed (headphones plugged in, etc.): reopen on the new default
      std::string e; gOut.reset(new WasapiOut(gListener->rx, false));
      if (!gOut->start(e)) { gError = e; leave(false); }
    }
    if (gListener) {
      auto s = gListener->stats();
      ULONGLONG now = GetTickCount64();
      gDenied = s.denied;
      if (s.connected) {
        gLastGood = now; bitsNow = gListener->bits();
        if (!gJoinPersisted) {
          gJoinPersisted = true;
          iniSet("join", "name", gJoinName); iniSet("join", "addr", gJoinAddr); iniSet("join", "auto", "1"); iniSet("join", "pin", gJoinPin); iniSet("app", "mode", "join");
          if (!gJoinPin.empty()) iniSet("pins", gJoinName.c_str(), gJoinPin);
        }
      }
      else if (!s.denied && gJoinPersisted && now - gLastGood > 10000 && gTick % 20 == 0) scan();   // a host that asked for a code is never retried by itself   // lost for 10 s: look for the host again (its address may have changed)
      if (s.nowPlaying != gSpoken) { gSpoken = s.nowPlaying; if (gSpeak && !s.nowPlaying.empty()) speak(s.nowPlaying); }
    }
  } else {
    if (gTab == 2 && gTick % 12 == 0) scan();
    bitsNow = hostBits();
  }
  if (bitsNow != gLastBits) { gLastBits = bitsNow; if (bitsNow) toast(bitsNow == 24 ? "Playing in 24-bit" : "Playing in 16-bit"); }
}
static void animate() {
  gConn += (gConnTarget - gConn) * 0.06f;
  float lv = levelNow(), t = std::sqrt(std::min(1.f, lv));
  gLevel = t > gLevel ? t : gLevel * 0.84f + t * 0.16f;
  if (IsWindowVisible(gWnd) && !IsIconic(gWnd)) InvalidateRect(gWnd, nullptr, FALSE);
}

// After a scan: rejoin the remembered host once at start-up, or follow it to a new address after a drop.
// It never loops: a start-up join is tried once, a code that was refused is never retried by itself, and a host that is
// merely slow to answer is left alone (the listener keeps probing it) unless it really moved to another address.
static void afterScan() {
  std::string name = gJoined ? gJoinName : iniGet("join", "name");
  if (name.empty() || name == (gName.empty() ? computerName() : gName)) return;     // never rejoin ourselves
  std::vector<usc::Endpoint> eps;
  { std::lock_guard<std::mutex> g(gFoundMx); for (auto& f : gFound) if (f.name == name) { eps = f.endpoints; break; } }
  if (eps.empty()) return;
  if (!gJoined) {
    if (gAutoTried || !gAutoJoin || gTab != 2 || anyOn() || iniGet("join", "auto") != "1") return;
    gAutoTried = true;                    // one attempt per launch, whatever happens
    PostMessageA(gWnd, WM_APP + 9, 0, 0);
    return;
  }
  if (gDenied || !gJoinPersisted) return;
  if (GetTickCount64() - gLastGood < 10000 || GetTickCount64() - gLastRejoin < 30000) return;
  bool same = eps.size() == gJoinCands.size();
  for (auto& e : eps) if (std::find(gJoinCands.begin(), gJoinCands.end(), e) == gJoinCands.end()) same = false;
  if (same) return;                       // same addresses: it is just not answering yet
  gLastRejoin = GetTickCount64(); logf("host moved, rejoining " + name);
  PostMessageA(gWnd, WM_APP + 9, 0, 0);
}

static void trayAdd(HWND h) {
  NOTIFYICONDATAW n{}; n.cbSize = sizeof n; n.hWnd = h; n.uID = 1; n.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
  n.uCallbackMessage = WM_TRAY; n.hIcon = LoadIcon(GetModuleHandle(nullptr), MAKEINTRESOURCE(1));
  wcscpy(n.szTip, L"Sora");
  Shell_NotifyIconW(NIM_ADD, &n);
}
static void trayRemove(HWND h) { NOTIFYICONDATAW n{}; n.cbSize = sizeof n; n.hWnd = h; n.uID = 1; Shell_NotifyIconW(NIM_DELETE, &n); }

static void toggleFullscreen(HWND h) {
  static WINDOWPLACEMENT wp; static LONG_PTR st;
  if (!gFullscreen) {
    wp.length = sizeof wp; GetWindowPlacement(h, &wp); st = GetWindowLongPtrA(h, GWL_STYLE);
    MONITORINFO mi{}; mi.cbSize = sizeof mi; GetMonitorInfoA(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mi);
    SetWindowLongPtrA(h, GWL_STYLE, (st & ~(LONG_PTR)WS_OVERLAPPEDWINDOW) | WS_POPUP);
    SetWindowPos(h, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_FRAMECHANGED);
  } else {
    SetWindowLongPtrA(h, GWL_STYLE, st); SetWindowPlacement(h, &wp);
    SetWindowPos(h, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
  }
  gFullscreen = !gFullscreen;
}
static Hit* hitAt(float x, float y) {
  for (int i = (int)gHits.size() - 1; i >= 0; i--) { Hit& hit = gHits[i]; float yy = hit.fixed ? y : y + gScroll; if (hit.r.Contains(PointF(x, yy))) return &hit; }
  return nullptr;
}

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  switch (m) {
    case WM_CREATE: {
      gWnd = h;
      HDC dc = GetDC(h); gScale = GetDeviceCaps(dc, LOGPIXELSX) / 96.f; ReleaseDC(h, dc);
      gEditFont = CreateFontW((int)(-15 * gScale), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
      gEditBrush = CreateSolidBrush(RGB(0x15, 0x1B, 0x22));
      auto mk = [&](int id, DWORD extra) { HWND e = CreateWindowExA(0, "EDIT", "", WS_CHILD | ES_AUTOHSCROLL | extra, 0, 0, 10, 10, h, (HMENU)(INT_PTR)id, nullptr, nullptr); SendMessageA(e, WM_SETFONT, (WPARAM)gEditFont, TRUE); return e; };
      gEdAddr = mk(1, 0); gEdCode = mk(2, ES_NUMBER); gEdName = mk(3, 0); gEdLink = mk(4, 0);
      SendMessageA(gEdAddr, EM_SETCUEBANNER, TRUE, (LPARAM)L"192.168.0.10 or usc://...");
      SendMessageA(gEdCode, EM_SETCUEBANNER, TRUE, (LPARAM)L"4 digits, if the host asks");
      SendMessageA(gEdName, EM_SETCUEBANNER, TRUE, (LPARAM)L"Name of this PC");
      SendMessageA(gEdLink, EM_SETCUEBANNER, TRUE, (LPARAM)L"https://example.com/song.mp3");
      SetWindowTextA(gEdAddr, iniGet("join", "addr").c_str());
      SetWindowTextA(gEdName, (gName.empty() ? computerName() : gName).c_str());
      RegisterHotKey(h, 1, MOD_CONTROL | MOD_ALT, VK_UP); RegisterHotKey(h, 2, MOD_CONTROL | MOD_ALT, VK_DOWN); RegisterHotKey(h, 3, MOD_CONTROL | MOD_ALT, 'M');
      trayAdd(h);
      SetTimer(h, 1, 250, nullptr);
      SetTimer(h, 2, 40, nullptr);
      return 0;
    }
    case WM_CTLCOLOREDIT: { HDC dc = (HDC)w; SetTextColor(dc, RGB(255, 255, 255)); SetBkColor(dc, RGB(0x15, 0x1B, 0x22)); return (LRESULT)gEditBrush; }
    case WM_PAINT: doPaint(h); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_FOUND: afterScan(); return 0;
    case WM_APP + 9: {   // auto-join the remembered host
      std::string name = iniGet("join", "name");
      std::vector<usc::Endpoint> e; std::string nm;
      { std::lock_guard<std::mutex> g(gFoundMx); for (auto& f : gFound) if (f.name == name) { e = f.endpoints; nm = f.name; break; } }
      if (!e.empty()) joinWith(e, nm, gJoined ? gJoinAddr : "", gJoined ? gJoinPin : iniGet("join", "pin"));
      return 0;
    }
    case WM_TIMER: if (w == 1) refreshStatus(); else animate(); return 0;
    case WM_MOUSEWHEEL: {
      gScroll -= (short)HIWORD(w) / 120.f * 60;
      gScroll = max(0.f, min(gScroll, max(0.f, gContentH - gH)));
      return 0;
    }
    case WM_LBUTTONDOWN: {
      SetFocus(h);
      float x = (short)LOWORD(l) / gScale, y = (short)HIWORD(l) / gScale;
      gRipples.push_back({x, y, GetTickCount64()});
      if (Hit* hit = hitAt(x, y)) {
        if (hit->slider) { gDrag = *hit; gDragging = true; SetCapture(h); hit->setv(x); }
        else { auto fn = hit->fn; fn(); }
      }
      return 0;
    }
    case WM_MOUSEMOVE: {
      gMX = (short)LOWORD(l) / gScale; gMY = (short)HIWORD(l) / gScale;
      if (gDragging) gDrag.setv(gMX);
      TRACKMOUSEEVENT te{sizeof te, TME_LEAVE, h, 0}; TrackMouseEvent(&te);
      return 0;
    }
    case WM_MOUSELEAVE: gMX = gMY = -1000; return 0;
    case WM_SETCURSOR:
      if (LOWORD(l) == HTCLIENT) { if (hitAt(gMX, gMY)) { SetCursor(LoadCursor(nullptr, IDC_HAND)); return TRUE; } SetCursor(LoadCursor(nullptr, IDC_ARROW)); return TRUE; }
      break;
    case WM_GETMINMAXINFO: {
      RECT r{0, 0, (LONG)(400 * gScale), (LONG)(600 * gScale)}; AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
      ((MINMAXINFO*)l)->ptMinTrackSize.x = r.right - r.left; ((MINMAXINFO*)l)->ptMinTrackSize.y = r.bottom - r.top; return 0;
    }
    case WM_SIZE: gScroll = max(0.f, min(gScroll, max(0.f, gContentH - gH))); return 0;
    case WM_KEYDOWN:
      if (w == VK_F11) { toggleFullscreen(h); return 0; }
      if (w == VK_ESCAPE && gFullscreen) { toggleFullscreen(h); return 0; }
      break;
    case WM_LBUTTONUP: if (gDragging) { gDragging = false; ReleaseCapture(); } return 0;
    case WM_HOTKEY:
      if (w == 1) gMaster = min(100, gMaster + 5); else if (w == 2) gMaster = max(0, gMaster - 5); else gMuteAll = !gMuteAll;
      masterChanged(); return 0;
    case WM_TRAY:
      if (l == WM_LBUTTONUP) { ShowWindow(h, SW_SHOW); SetForegroundWindow(h); }
      else if (l == WM_RBUTTONUP) {
        HMENU m = CreatePopupMenu();
        AppendMenuW(m, MF_STRING, 1, L"Open"); AppendMenuW(m, MF_STRING, 2, gMuteAll ? L"Unmute all" : L"Mute all");
        AppendMenuW(m, MF_STRING, 3, L"Volume up"); AppendMenuW(m, MF_STRING, 4, L"Volume down"); AppendMenuW(m, MF_SEPARATOR, 0, nullptr); AppendMenuW(m, MF_STRING, 5, L"Quit");
        POINT p; GetCursorPos(&p); SetForegroundWindow(h);
        int c = TrackPopupMenu(m, TPM_RETURNCMD | TPM_NONOTIFY, p.x, p.y, 0, h, nullptr);
        DestroyMenu(m);
        if (c == 1) { ShowWindow(h, SW_SHOW); SetForegroundWindow(h); }
        else if (c == 2) { gMuteAll = !gMuteAll; masterChanged(); }
        else if (c == 3) { gMaster = min(100, gMaster + 5); masterChanged(); }
        else if (c == 4) { gMaster = max(0, gMaster - 5); masterChanged(); }
        else if (c == 5) DestroyWindow(h);
      }
      return 0;
    case WM_CLOSE: ShowWindow(h, SW_HIDE); return 0;   // keeps playing from the notification area
    case WM_DESTROY:
      KillTimer(h, 1); KillTimer(h, 2); trayRemove(h);
      UnregisterHotKey(h, 1); UnregisterHotKey(h, 2); UnregisterHotKey(h, 3);
      gOut.reset(); gListener.reset(); gJoined = false; stopHost(); PostQuitMessage(0); return 0;
  }
  return DefWindowProcA(h, m, w, l);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE, LPSTR cmd, int show) {
  GdiplusStartupInput gi; ULONG_PTR tok; GdiplusStartup(&tok, &gi, nullptr);
  FontFamily fam(L"Segoe UI"), ser(L"Georgia"); gFam = &fam; gSerif = &ser; gStart = gTabStart = GetTickCount64();
  if (HRSRC r = FindResourceA(nullptr, MAKEINTRESOURCEA(2), (LPCSTR)RT_RCDATA)) {
    if (HGLOBAL g = LoadResource(nullptr, r)) if (IStream* s = SHCreateMemStream((const BYTE*)LockResource(g), SizeofResource(nullptr, r))) { gLogo = new Image(s); s->Release(); }
  }
  char p[MAX_PATH] = "";
  std::string dir = GetEnvironmentVariableA("LOCALAPPDATA", p, sizeof p) ? std::string(p) + "\\" : "";
  gLogPath = dir + "Sora.log"; { std::string old; loadFile(gLogPath, old); if (old.size() > 60000) DeleteFileA(gLogPath.c_str()); }
  logf("start");
  gIni = dir + "UniversalSyncCast.ini"; gDevFile = dir + "UniversalSyncCast.devices";   // same files as before, so settings carry over
  gDeviceId = usc::deviceId(iniGet("app", "deviceId")); iniSet("app", "deviceId", gDeviceId);
  gPin = iniGet("host", "pin");
  if (gPin.empty()) { char b[8]; snprintf(b, sizeof b, "%04d", (int)(GetTickCount64() * 2654435761u % 10000)); gPin = b; iniSet("host", "pin", gPin); }
  gRequirePin = iniGet("host", "requirePin", "1") != "0";
  gMargin = atoi(iniGet("host", "margin", "25").c_str());
  gAutoJoin = iniGet("app", "autoJoin", "1") != "0";
  gExclusive = iniGet("app", "exclusive", "0") == "1";
  gName = iniGet("app", "name");
  gOnboarded = iniGet("app", "onboarded") == "1";
  qConceal = iniGet("quality", "conceal", "1") != "0"; qRepair = iniGet("quality", "repair", "1") != "0"; q24 = iniGet("quality", "bit24", "0") == "1";
  qAdaptive = iniGet("quality", "adaptive", "1") != "0"; gSpeak = iniGet("quality", "speak", "0") == "1"; gSongsHere = iniGet("quality", "songsHere", "1") != "0";
  for (int i = 0; i < 3; i++) gZoneSrc[i] = atoi(iniGet("zones", ("z" + num(i)).c_str(), "0").c_str());
  { HKEY k; if (RegOpenKeyExA(HKEY_CURRENT_USER, "Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_QUERY_VALUE, &k) == ERROR_SUCCESS) { gAutoStart = RegQueryValueExA(k, "Sora", nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS; RegCloseKey(k); } }
  gLocalIps = localIps();

  WNDCLASSA wc{};
  wc.lpfnWndProc = proc; wc.hInstance = inst; wc.lpszClassName = "SoraWindow";
  wc.hCursor = LoadCursor(nullptr, IDC_ARROW); wc.hbrBackground = nullptr; wc.hIcon = LoadIcon(inst, MAKEINTRESOURCE(1));
  RegisterClassA(&wc);
  HDC dc = GetDC(nullptr); float sc = GetDeviceCaps(dc, LOGPIXELSX) / 96.f; ReleaseDC(nullptr, dc);
  RECT r{0, 0, (int)(kW * sc), (int)(kH * sc)};
  DWORD style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
  AdjustWindowRect(&r, style, FALSE);
  HWND h = CreateWindowA("SoraWindow", "Sora", style, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, nullptr, nullptr, inst, nullptr);
  bool hidden = strstr(cmd, "--hidden") != nullptr;
  ShowWindow(h, hidden ? SW_HIDE : show);

  bool wasJoin = iniGet("app", "mode") == "join" && gAutoJoin && iniGet("join", "auto") == "1";
  if (wasJoin && gOnboarded) {
    gTab = 2; scan();
    std::string addr = iniGet("join", "addr");
    if (!addr.empty()) { SetWindowTextA(gEdAddr, addr.c_str()); SetWindowTextA(gEdCode, iniGet("join", "pin").c_str()); joinTyped(); }
    if (!gJoined) startHost();
  } else if (gOnboarded) startHost();

  MSG msg;
  while (GetMessageA(&msg, nullptr, 0, 0) > 0) {
    if (!IsDialogMessageA(h, &msg)) { TranslateMessage(&msg); DispatchMessageA(&msg); }
  }
  GdiplusShutdown(tok);
  return 0;
}

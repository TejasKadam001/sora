#include <jni.h>
#include <cstdio>
#include <memory>
#include <mutex>
#include "aaudio_out.h"
#include "usc.h"

static std::unique_ptr<usc::Listener> g_listener;
static std::unique_ptr<AAudioOut> g_out;
static std::unique_ptr<usc::Host> g_host;
static std::mutex g_mx;

static std::string str(JNIEnv* env, jstring s) {
  if (!s) return "";
  const char* c = env->GetStringUTFChars(s, nullptr);
  std::string r = c;
  env->ReleaseStringUTFChars(s, c);
  return r;
}

extern "C" {

// ---------------------------------------------------------------- finding hosts
// Returns {"name|needsPin|ip:port,ip:port", ...}
JNIEXPORT jobjectArray JNICALL Java_org_synccast_universal_MainActivity_nativeDiscover(JNIEnv* env, jclass) {
  auto found = usc::discover(1200);
  jclass sc = env->FindClass("java/lang/String");
  jobjectArray arr = env->NewObjectArray((jsize)found.size(), sc, nullptr);
  for (size_t i = 0; i < found.size(); i++) {
    std::string s = found[i].name + "|" + (found[i].needsPin ? "1" : "0") + "|";
    for (size_t k = 0; k < found[i].endpoints.size(); k++) {
      if (k) s += ",";
      s += found[i].endpoints[k].str() + ":" + std::to_string(found[i].endpoints[k].port);
    }
    env->SetObjectArrayElement(arr, (jsize)i, env->NewStringUTF(s.c_str()));
  }
  return arr;
}

// "usc://ip:port?pin=1234&name=Mac" -> "addr|pin|name" or "" when it is not such a link
JNIEXPORT jstring JNICALL Java_org_synccast_universal_MainActivity_nativeParseLink(JNIEnv* env, jclass, jstring text) {
  std::string a, p, n;
  if (!usc::parseLink(str(env, text), a, p, n)) return env->NewStringUTF("");
  return env->NewStringUTF((a + "|" + p + "|" + n).c_str());
}

// ---------------------------------------------------------------- listening
static bool g_conceal = true;
JNIEXPORT jstring JNICALL Java_org_synccast_universal_MainActivity_nativeJoin(JNIEnv* env, jclass, jstring addrs, jstring name, jstring pin, jstring id) {
  std::lock_guard<std::mutex> g(g_mx);
  g_out.reset(); g_listener.reset();
  std::string list = str(env, addrs), myName = str(env, name);
  std::vector<usc::Endpoint> cands;
  size_t s = 0;
  while (s <= list.size()) {
    size_t e = list.find(',', s); if (e == std::string::npos) e = list.size();
    usc::Endpoint ep;
    if (usc::Endpoint::parse(list.substr(s, e - s), usc::kDefaultPort, ep)) cands.push_back(ep);
    s = e + 1;
  }
  std::string err;
  if (cands.empty()) return env->NewStringUTF("Pick a host from the list, or type its address.");
  g_listener.reset(new usc::Listener(cands, 0, myName, str(env, pin), str(env, id)));
  if (!g_listener->start(err)) { g_listener.reset(); return env->NewStringUTF(err.c_str()); }
  g_listener->rx.setConceal(g_conceal);
  g_out.reset(new AAudioOut(g_listener->rx));
  if (!g_out->start(err)) { g_out.reset(); g_listener.reset(); return env->NewStringUTF(err.c_str()); }
  return env->NewStringUTF("");
}

JNIEXPORT void JNICALL Java_org_synccast_universal_MainActivity_nativeConceal(JNIEnv*, jclass, jboolean on) {
  std::lock_guard<std::mutex> g(g_mx); g_conceal = on; if (g_listener) g_listener->rx.setConceal(on);
}
JNIEXPORT jfloat JNICALL Java_org_synccast_universal_MainActivity_nativeLevel(JNIEnv*, jclass) {
  std::lock_guard<std::mutex> g(g_mx); return g_listener ? (jfloat)g_listener->rx.peak() : 0.f;
}
JNIEXPORT void JNICALL Java_org_synccast_universal_MainActivity_nativeLeave(JNIEnv*, jclass) {
  std::lock_guard<std::mutex> g(g_mx);
  g_out.reset(); g_listener.reset();
}

JNIEXPORT jdouble JNICALL Java_org_synccast_universal_MainActivity_nativeAddTrim(JNIEnv*, jclass, jdouble ms) {
  std::lock_guard<std::mutex> g(g_mx);
  return g_listener ? g_listener->rx.addTrim(ms) : 0.0;
}

// "state|link|rttMs|speakerMs|lost|late|slips|peak|trimMs|health|switches|volume|mute|channel|extraMs|denied|repaired|nowPlaying|description"
JNIEXPORT jstring JNICALL Java_org_synccast_universal_MainActivity_nativeStats(JNIEnv* env, jclass) {
  std::lock_guard<std::mutex> g(g_mx);
  if (!g_listener) return env->NewStringUTF("");
  if (g_out && g_out->failed()) {   // speaker changed: reopen on the new route
    std::string err;
    g_out.reset(new AAudioOut(g_listener->rx));
    if (!g_out->start(err)) g_out.reset();
  }
  auto s = g_listener->stats();
  std::string np = s.nowPlaying;
  for (auto& ch : np) if (ch == '|' || ch == '\n') ch = '/';
  char b[400];
  snprintf(b, sizeof b, "%d|%s|%.2f|%.1f|%d|%d|%d|%.3f|%.1f|%d|%d|%d|%d|%d|%d|%d|%d|", s.connected ? 2 : (s.reachable ? 1 : 0), s.link.c_str(), s.rttMs,
           s.latencyMs, s.lost, s.late, s.slips, g_listener->rx.peak(), g_listener->rx.trimMs(), s.health, s.switches, s.volume, s.mute ? 1 : 0,
           s.channel, s.extraMs, s.denied ? 1 : 0, s.repaired);
  std::string out = std::string(b) + np + "|" + (g_out ? g_out->description() : std::string("speaker closed"));
  return env->NewStringUTF(out.c_str());
}

// ---------------------------------------------------------------- hosting (sharing this phone's sound)
JNIEXPORT jstring JNICALL Java_org_synccast_universal_MainActivity_nativeHostStart(JNIEnv* env, jclass, jstring name, jstring pin, jstring settings, jint margin) {
  std::lock_guard<std::mutex> g(g_mx);
  if (g_host) return env->NewStringUTF("");
  g_host.reset(new usc::Host(str(env, name)));
  g_host->loadSettings(str(env, settings));
  g_host->setPin(str(env, pin));
  g_host->setNet(margin);
  std::string err;
  if (!g_host->start(err)) { g_host.reset(); return env->NewStringUTF((err + " Is Sora already open?").c_str()); }
  return env->NewStringUTF("");
}
JNIEXPORT jstring JNICALL Java_org_synccast_universal_MainActivity_nativeHostStop(JNIEnv* env, jclass) {
  std::lock_guard<std::mutex> g(g_mx);
  std::string s = g_host ? g_host->saveSettings() : "";
  g_host.reset();
  return env->NewStringUTF(s.c_str());
}
JNIEXPORT void JNICALL Java_org_synccast_universal_MainActivity_nativeHostSetPin(JNIEnv* env, jclass, jstring pin) {
  std::lock_guard<std::mutex> g(g_mx); if (g_host) g_host->setPin(str(env, pin));
}
JNIEXPORT void JNICALL Java_org_synccast_universal_MainActivity_nativeHostSetMaster(JNIEnv*, jclass, jint vol, jboolean mute) {
  std::lock_guard<std::mutex> g(g_mx); if (g_host) g_host->setMaster(vol, mute);
}
JNIEXPORT void JNICALL Java_org_synccast_universal_MainActivity_nativeHostSetNet(JNIEnv*, jclass, jint margin) {
  std::lock_guard<std::mutex> g(g_mx); if (g_host) g_host->setNet(margin);
}
// field: 0 volume (absolute), 1 mute (toggle), 2 channel (absolute), 3 offset (delta ms), 4 Bluetooth delay (delta ms)
JNIEXPORT void JNICALL Java_org_synccast_universal_MainActivity_nativeHostEdit(JNIEnv* env, jclass, jstring id, jint field, jdouble value) {
  std::lock_guard<std::mutex> g(g_mx);
  if (!g_host) return;
  g_host->edit(str(env, id), [&](usc::DeviceSettings& s) {
    switch (field) {
      case 0: s.volume = (int)value; break;
      case 1: s.mute = !s.mute; break;
      case 2: s.channel = (int)value; break;
      case 3: s.trimMs = std::max(-300.0, std::min(300.0, s.trimMs + value)); break;
      case 4: s.extraMs = std::max(0, std::min(2000, s.extraMs + (int)value)); break;
      case 5: s.zone = std::max(0, std::min(2, (int)value)); break;
    }
  });
}
// one line per speaker: id \t name \t link \t health(-1 unknown) \t volume \t mute \t channel \t trimMs \t extraMs \t netMs \t speakerMs \t lost \t late
JNIEXPORT jstring JNICALL Java_org_synccast_universal_MainActivity_nativeHostPeers(JNIEnv* env, jclass) {
  std::lock_guard<std::mutex> g(g_mx);
  std::string out;
  if (g_host) {
    for (auto& p : g_host->peers()) {
      char b[400];
      std::string nm = !p.s.name.empty() ? p.s.name : (p.st.name.empty() ? "Speaker" : p.st.name);
      snprintf(b, sizeof b, "%s\t%s\t%s\t%d\t%d\t%d\t%d\t%.0f\t%d\t%.1f\t%.0f\t%d\t%d\t%d\n", p.id.c_str(), nm.c_str(), p.st.link.c_str(),
               p.hasStatus ? p.st.health : -1, p.s.volume, p.s.mute ? 1 : 0, p.s.channel, p.s.trimMs, p.s.extraMs, p.st.rttMaxMs, p.st.latencyMs, p.st.lost, p.st.late, p.s.zone);
      out += b;
    }
  }
  return env->NewStringUTF(out.c_str());
}
JNIEXPORT jstring JNICALL Java_org_synccast_universal_MainActivity_nativeHostInfo(JNIEnv* env, jclass) {   // "bufferMs|count|dirtySettings"
  std::lock_guard<std::mutex> g(g_mx);
  if (!g_host) return env->NewStringUTF("");
  std::string s = std::to_string((int)g_host->bufferMs()) + "|" + std::to_string(g_host->count()) + "|";
  if (g_host->takeDirty()) s += g_host->saveSettings();
  return env->NewStringUTF(s.c_str());
}
JNIEXPORT void JNICALL Java_org_synccast_universal_MainActivity_nativeQuality(JNIEnv*, jclass, jboolean b24, jboolean repair, jboolean adaptive) {
  std::lock_guard<std::mutex> g(g_mx); if (g_host) g_host->setQuality(b24, repair, adaptive);
}
JNIEXPORT jint JNICALL Java_org_synccast_universal_MainActivity_nativeBits(JNIEnv*, jclass) {
  std::lock_guard<std::mutex> g(g_mx); return g_listener ? g_listener->bits() : 0;
}
JNIEXPORT jboolean JNICALL Java_org_synccast_universal_MainActivity_nativeActive24(JNIEnv*, jclass) {
  std::lock_guard<std::mutex> g(g_mx); return g_host ? g_host->active24() : true;
}
JNIEXPORT void JNICALL Java_org_synccast_universal_MainActivity_nativeHostZone(JNIEnv*, jclass, jint zone, jint source) {
  std::lock_guard<std::mutex> g(g_mx); if (g_host) g_host->setZoneSource(zone, source);
}
JNIEXPORT void JNICALL Java_org_synccast_universal_MainActivity_nativeHostSongs(JNIEnv*, jclass, jboolean on) {
  std::lock_guard<std::mutex> g(g_mx); if (g_host) g_host->setSongsActive(on);
}
JNIEXPORT void JNICALL Java_org_synccast_universal_MainActivity_nativeHostNow(JNIEnv* env, jclass, jstring text) {
  std::lock_guard<std::mutex> g(g_mx); if (g_host) g_host->setNowPlaying(str(env, text));
}
// Interleaved 16-bit stereo, 48 kHz, from any source. source 0 = songs, 1 = live. adjustNs is added to "now" to say
// when the first frame would be heard on this phone's own speaker.
JNIEXPORT void JNICALL Java_org_synccast_universal_MainActivity_nativePush(JNIEnv* env, jclass, jshortArray pcm, jint frames, jint source, jlong adjustNs) {
  usc::Host* h;
  { std::lock_guard<std::mutex> g(g_mx); h = g_host.get(); }
  if (!h || frames <= 0) return;
  std::vector<float> f((size_t)frames * 2);
  std::vector<jshort> tmp((size_t)frames * 2);
  env->GetShortArrayRegion(pcm, 0, frames * 2, tmp.data());
  for (int i = 0; i < frames * 2; i++) f[i] = tmp[i] / 32768.f;
  h->pushAudio(f.data(), frames, (uint64_t)((int64_t)usc::nowNs() + adjustNs), source);
}
// Interleaved 16-bit stereo, 48 kHz, as just read from AudioRecord.
JNIEXPORT void JNICALL Java_org_synccast_universal_ShareService_nativePush(JNIEnv* env, jclass, jshortArray pcm, jint frames) {
  usc::Host* h;
  { std::lock_guard<std::mutex> g(g_mx); h = g_host.get(); }
  if (!h || frames <= 0) return;
  static std::vector<float> f;
  f.resize((size_t)frames * 2);
  std::vector<jshort> tmp((size_t)frames * 2);
  env->GetShortArrayRegion(pcm, 0, frames * 2, tmp.data());
  for (int i = 0; i < frames * 2; i++) f[i] = tmp[i] / 32768.f;
  // The read just returned, so these frames were captured up to now; the phone speaker adds ~20 ms before they are heard.
  uint64_t heard = usc::nowNs() - (uint64_t)frames * 1000000000ull / 48000 + 20000000;
  h->pushAudio(f.data(), frames, heard, 1);
}

}  // extern "C"

#include "wasapi_out.h"

#include <windows.h>
#include <audioclient.h>
#include <avrt.h>
#include <mmdeviceapi.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {
const GUID kSubPcm   = {0x00000001, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
const GUID kSubFloat = {0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
const DWORD kSpeakerL = 0x1, kSpeakerR = 0x2;
template <class T> void rel(T*& p) { if (p) { p->Release(); p = nullptr; } }

enum class Fmt { F32, I32, I16 };

WAVEFORMATEXTENSIBLE makeFmt(Fmt f, int rate, int ch) {
  WAVEFORMATEXTENSIBLE w{};
  int bits = f == Fmt::I16 ? 16 : 32;
  w.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
  w.Format.nChannels = (WORD)ch;
  w.Format.nSamplesPerSec = rate;
  w.Format.wBitsPerSample = (WORD)bits;
  w.Format.nBlockAlign = (WORD)(ch * bits / 8);
  w.Format.nAvgBytesPerSec = rate * w.Format.nBlockAlign;
  w.Format.cbSize = 22;
  w.Samples.wValidBitsPerSample = (WORD)(f == Fmt::I32 ? 24 : bits);
  w.dwChannelMask = ch == 2 ? (kSpeakerL | kSpeakerR) : 0;
  w.SubFormat = f == Fmt::F32 ? kSubFloat : kSubPcm;
  return w;
}

Fmt classify(const WAVEFORMATEX* w) {
  bool isFloat = w->wFormatTag == WAVE_FORMAT_IEEE_FLOAT;
  if (w->wFormatTag == WAVE_FORMAT_EXTENSIBLE) {
    auto* x = (const WAVEFORMATEXTENSIBLE*)w;
    isFloat = IsEqualGUID(x->SubFormat, kSubFloat) != 0;
  }
  if (isFloat) return Fmt::F32;
  return w->wBitsPerSample == 16 ? Fmt::I16 : Fmt::I32;
}
}  // namespace

bool WasapiOut::start(std::string& err) {
  stop();
  failed_ = false; ready_ = false; err_.clear(); desc_.clear();
  running_ = true;
  stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  th_ = std::thread([this] { run(nullptr); });
  for (int i = 0; i < 400 && !ready_ && !failed_; i++) usc::sleepMs(10);   // wait up to 4 s for the device to open
  if (failed_ || !ready_) { err = err_.empty() ? "The speaker did not start." : err_; stop(); return false; }
  return true;
}

void WasapiOut::stop() {
  running_ = false;
  if (stopEvent_) SetEvent((HANDLE)stopEvent_);
  if (th_.joinable()) th_.join();
  if (stopEvent_) { CloseHandle((HANDLE)stopEvent_); stopEvent_ = nullptr; }
}

void WasapiOut::run(std::string*) {
  HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  IMMDeviceEnumerator* en = nullptr;
  IMMDevice* dev = nullptr;
  IAudioClient* ac = nullptr;
  IAudioClient3* ac3 = nullptr;
  IAudioRenderClient* rc = nullptr;
  WAVEFORMATEX* mix = nullptr;
  HANDLE evt = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  auto fail = [&](const std::string& m) { err_ = m; failed_ = true; };
  auto cleanup = [&] {
    if (ac) ac->Stop();
    rel(rc); rel(ac3); rel(ac); rel(dev); rel(en);
    if (mix) { CoTaskMemFree(mix); mix = nullptr; }
    if (evt) CloseHandle(evt);
    CoUninitialize();
  };
  if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) { fail("Windows audio is not available."); cleanup(); return; }

  hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&en);
  if (FAILED(hr) || FAILED(en->GetDefaultAudioEndpoint(eRender, eConsole, &dev))) { fail("No speaker found. Plug in or enable an output device."); cleanup(); return; }

  auto activate = [&]() -> bool {
    rel(ac3); rel(ac);
    if (SUCCEEDED(dev->Activate(__uuidof(IAudioClient3), CLSCTX_ALL, nullptr, (void**)&ac3)) && ac3) { ac = ac3; ac->AddRef(); return true; }
    ac3 = nullptr;
    return SUCCEEDED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&ac)) && ac;
  };
  if (!activate()) { fail("Could not open the speaker."); cleanup(); return; }
  if (FAILED(ac->GetMixFormat(&mix))) { fail("Could not read the speaker format."); cleanup(); return; }

  int rate = (int)mix->nSamplesPerSec, ch = mix->nChannels;
  Fmt fmt = classify(mix);
  bool gotExclusive = false;
  char d[160];
  UINT32 bufFrames = 0;
  int64_t extraNs = 0;   // delay between "our buffer is drained" and "you hear it" beyond what we can measure

  if (exclusive_) {
    WAVEFORMATEXTENSIBLE cand[3] = {makeFmt(Fmt::F32, 48000, 2), makeFmt(Fmt::I32, 48000, 2), makeFmt(Fmt::I16, 48000, 2)};
    Fmt kinds[3] = {Fmt::F32, Fmt::I32, Fmt::I16};
    for (int i = 0; i < 3 && !gotExclusive; i++) {
      if (ac->IsFormatSupported(AUDCLNT_SHAREMODE_EXCLUSIVE, (WAVEFORMATEX*)&cand[i], nullptr) != S_OK) continue;
      REFERENCE_TIME defP = 0, minP = 0;
      ac->GetDevicePeriod(&defP, &minP);
      REFERENCE_TIME hns = minP > 0 ? minP : defP;
      HRESULT h = ac->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, hns, hns, (WAVEFORMATEX*)&cand[i], nullptr);
      if (h == AUDCLNT_E_BUFFER_SIZE_NOT_ALIGNED) {
        UINT32 frames = 0;
        ac->GetBufferSize(&frames);
        activate();
        hns = (REFERENCE_TIME)(10000000.0 / 48000 * frames + 0.5);
        h = ac->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, hns, hns, (WAVEFORMATEX*)&cand[i], nullptr);
      }
      if (SUCCEEDED(h)) { gotExclusive = true; fmt = kinds[i]; rate = 48000; ch = 2; }
      else activate();   // a failed Initialize leaves the client unusable: get a fresh one
    }
    if (!gotExclusive) { CoTaskMemFree(mix); mix = nullptr; ac->GetMixFormat(&mix); }
  }

  if (!gotExclusive) {
    bool ok = false;
    if (ac3) {
      UINT32 defP = 0, fund = 0, minP = 0, maxP = 0;
      if (SUCCEEDED(ac3->GetSharedModeEnginePeriod(mix, &defP, &fund, &minP, &maxP))) {
        if (SUCCEEDED(ac3->InitializeSharedAudioStream(AUDCLNT_STREAMFLAGS_EVENTCALLBACK, minP, mix, nullptr))) {
          ok = true;
          extraNs = (int64_t)((double)minP * 1e9 / rate);
          snprintf(d, sizeof d, "Low-latency shared mode: %u-frame buffer (%.1f ms)", minP, minP * 1000.0 / rate);
          desc_ = d;
        }
      }
      if (!ok) activate();
    }
    if (!ok) {   // older driver: the normal Windows buffer
      REFERENCE_TIME defP = 0, minP = 0;
      ac->GetDevicePeriod(&defP, &minP);
      if (FAILED(ac->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, 0, 0, mix, nullptr))) { fail("The speaker refused to start."); cleanup(); return; }
      extraNs = defP * 100;
      snprintf(d, sizeof d, "Standard shared mode (this driver has no low-latency mode): %.1f ms buffer", defP / 10000.0);
      desc_ = d;
    }
  }

  if (FAILED(ac->SetEventHandle(evt)) || FAILED(ac->GetBufferSize(&bufFrames)) ||
      FAILED(ac->GetService(__uuidof(IAudioRenderClient), (void**)&rc))) { fail("Could not set up the speaker."); cleanup(); return; }
  if (gotExclusive) {
    snprintf(d, sizeof d, "Exclusive mode: %u-frame buffer (%.1f ms) straight to the sound card", bufFrames, bufFrames * 1000.0 / rate);
    desc_ = d;
  }
  REFERENCE_TIME lat = 0;
  ac->GetStreamLatency(&lat);
  rx_.setOutputLatencyNs((int64_t)lat * 100 + extraNs);

  int bytesPerFrame = gotExclusive ? (fmt == Fmt::I16 ? 4 : 8) : mix->nBlockAlign;
  {  // prime the buffer with silence, then start
    BYTE* p = nullptr;
    if (SUCCEEDED(rc->GetBuffer(bufFrames, &p))) { memset(p, 0, (size_t)bufFrames * bytesPerFrame); rc->ReleaseBuffer(bufFrames, 0); }
  }
  DWORD task = 0;
  HANDLE mm = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
  if (mm) AvSetMmThreadPriority(mm, AVRT_PRIORITY_CRITICAL);
  if (FAILED(ac->Start())) { fail("The speaker would not start."); cleanup(); return; }

  usc::HeardClock hc(rate);
  int64_t frame = bufFrames;   // frames handed over so far (including the silence we primed)
  std::vector<float> tmp(8192 * 2);
  HANDLE waits[2] = {evt, (HANDLE)stopEvent_};
  ready_ = true;

  while (running_) {
    DWORD w = WaitForMultipleObjects(2, waits, FALSE, 2000);
    if (w != WAIT_OBJECT_0) { if (w == WAIT_TIMEOUT) { failed_ = true; err_ = "speaker stopped answering"; } break; }
    UINT32 pad = 0;
    if (FAILED(ac->GetCurrentPadding(&pad))) { failed_ = true; err_ = "speaker changed"; break; }
    UINT32 n = bufFrames - pad;
    if (n == 0) continue;
    if (n > 8192) n = 8192;
    BYTE* out = nullptr;
    if (FAILED(rc->GetBuffer(n, &out))) { failed_ = true; err_ = "speaker changed"; break; }
    // This buffer will be heard after the `pad` frames already queued play out, plus the engine/device delay.
    int64_t est = (int64_t)usc::nowNs() + (int64_t)((double)pad * 1e9 / rate) + extraNs;
    int64_t heard = hc.update(frame, est);
    rx_.render(tmp.data(), (int)n, heard, rate);
    int outCh = gotExclusive ? 2 : ch;
    if (fmt == Fmt::F32) {
      float* o = (float*)out;
      if (outCh == 2) memcpy(o, tmp.data(), (size_t)n * 8);
      else { memset(o, 0, (size_t)n * outCh * 4); for (UINT32 i = 0; i < n; i++) { o[i * outCh] = tmp[2 * i]; o[i * outCh + 1] = tmp[2 * i + 1]; } }
    } else if (fmt == Fmt::I16) {
      int16_t* o = (int16_t*)out;
      if (outCh != 2) memset(o, 0, (size_t)n * outCh * 2);
      for (UINT32 i = 0; i < n; i++)
        for (int k = 0; k < 2; k++) o[i * outCh + k] = (int16_t)lrintf(std::fmax(-1.f, std::fmin(1.f, tmp[2 * i + k])) * 32767.f);
    } else {
      int32_t* o = (int32_t*)out;
      if (outCh != 2) memset(o, 0, (size_t)n * outCh * 4);
      for (UINT32 i = 0; i < n; i++)
        for (int k = 0; k < 2; k++) o[i * outCh + k] = (int32_t)lrint((double)std::fmax(-1.f, std::fmin(1.f, tmp[2 * i + k])) * 2147483647.0);
    }
    rc->ReleaseBuffer(n, 0);
    frame += n;
  }
  if (mm) AvRevertMmThreadCharacteristics(mm);
  cleanup();
}

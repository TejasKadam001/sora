#include "loopback_in.h"

#include <windows.h>
#include <audioclient.h>
#include <avrt.h>
#include <mmdeviceapi.h>
#include <cmath>
#include <cstring>
#include <vector>

namespace {
template <class T> void rel(T*& p) { if (p) { p->Release(); p = nullptr; } }
const GUID kSubFloat = {0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};

// --- per-app capture (Windows "process loopback"). Declared here because older headers lack them.
struct ProcLoopbackParams { DWORD TargetProcessId; int ProcessLoopbackMode; };   // mode 0 = include this app (and its helpers)
struct ActivationParams { int ActivationType; ProcLoopbackParams Params; };       // type 1 = process loopback

class Handler : public IActivateAudioInterfaceCompletionHandler {
 public:
  HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  ~Handler() { CloseHandle(done); }
  STDMETHODIMP QueryInterface(REFIID id, void** out) override {
    if (id == __uuidof(IUnknown) || id == __uuidof(IActivateAudioInterfaceCompletionHandler)) { *out = this; return S_OK; }
    *out = nullptr; return E_NOINTERFACE;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return 2; }     // lives on the stack of run()
  STDMETHODIMP_(ULONG) Release() override { return 1; }
  STDMETHODIMP ActivateCompleted(IActivateAudioInterfaceAsyncOperation*) override { SetEvent(done); return S_OK; }
};

IAudioClient* activateProcess(DWORD pid) {
  typedef HRESULT(WINAPI * Fn)(LPCWSTR, REFIID, PROPVARIANT*, IActivateAudioInterfaceCompletionHandler*, IActivateAudioInterfaceAsyncOperation**);
  HMODULE m = LoadLibraryW(L"mmdevapi.dll");
  Fn fn = m ? (Fn)GetProcAddress(m, "ActivateAudioInterfaceAsync") : nullptr;
  if (!fn) return nullptr;
  ActivationParams ap{1, {pid, 0}};
  PROPVARIANT pv{};
  pv.vt = VT_BLOB; pv.blob.cbSize = sizeof ap; pv.blob.pBlobData = (BYTE*)&ap;
  Handler h;
  IActivateAudioInterfaceAsyncOperation* op = nullptr;
  if (FAILED(fn(L"VAD\\Process_Loopback", __uuidof(IAudioClient), &pv, &h, &op)) || !op) return nullptr;
  WaitForSingleObject(h.done, 5000);
  HRESULT hr = E_FAIL; IUnknown* unk = nullptr;
  op->GetActivateResult(&hr, &unk);
  rel(op);
  IAudioClient* ac = nullptr;
  if (SUCCEEDED(hr) && unk) unk->QueryInterface(__uuidof(IAudioClient), (void**)&ac);
  rel(unk);
  return ac;
}
}  // namespace

bool LoopbackIn::start(std::string& err) {
  stop();
  running_ = true; failed_ = false; ready_ = false; err_.clear();
  th_ = std::thread([this] { run(); });
  for (int i = 0; i < 600 && !ready_ && !failed_; i++) usc::sleepMs(10);
  if (failed_ || !ready_) { err = err_.empty() ? "Could not start capturing." : err_; stop(); return false; }
  return true;
}
void LoopbackIn::stop() {
  running_ = false;
  if (th_.joinable()) th_.join();
}

void LoopbackIn::run() {
  CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  IMMDeviceEnumerator* en = nullptr;
  IMMDevice* dev = nullptr;
  IAudioClient* ac = nullptr;
  IAudioCaptureClient* cc = nullptr;
  WAVEFORMATEX* mix = nullptr;
  WAVEFORMATEX own{};
  auto fail = [&](const std::string& m) { err_ = m; failed_ = true; };
  auto cleanup = [&] {
    if (ac) ac->Stop();
    rel(cc); rel(ac); rel(dev); rel(en);
    if (mix) CoTaskMemFree(mix);
    CoUninitialize();
  };
  DWORD flags = lineIn_ ? 0 : AUDCLNT_STREAMFLAGS_LOOPBACK;
  const WAVEFORMATEX* fmt = nullptr;
  if (pid_ != 0 && !lineIn_) {
    ac = activateProcess((DWORD)pid_);
    if (!ac) { fail("Capturing one app needs Windows 11 (or a recent Windows 10). Choose 'Whole PC' instead."); cleanup(); return; }
    own.wFormatTag = WAVE_FORMAT_IEEE_FLOAT; own.nChannels = 2; own.nSamplesPerSec = 48000; own.wBitsPerSample = 32;
    own.nBlockAlign = 8; own.nAvgBytesPerSec = 48000 * 8;
    fmt = &own;
    flags |= AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
  } else {
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&en)) ||
        FAILED(en->GetDefaultAudioEndpoint(lineIn_ ? eCapture : eRender, eConsole, &dev))) { fail(lineIn_ ? "No audio input found. Plug in a line-in cable or microphone." : "No speaker found to capture."); cleanup(); return; }
    if (FAILED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&ac)) || FAILED(ac->GetMixFormat(&mix))) {
      fail("Could not open the PC's audio for capture."); cleanup(); return;
    }
    fmt = mix;
  }
  if (FAILED(ac->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 10000000 / 10, 0, fmt, nullptr)) ||
      FAILED(ac->GetService(__uuidof(IAudioCaptureClient), (void**)&cc))) { fail("Windows refused to share this PC's audio."); cleanup(); return; }
  int ch = fmt->nChannels, rate = (int)fmt->nSamplesPerSec, bits = fmt->wBitsPerSample;
  bool isFloat = fmt->wFormatTag == WAVE_FORMAT_IEEE_FLOAT;
  if (fmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE) isFloat = IsEqualGUID(((const WAVEFORMATEXTENSIBLE*)fmt)->SubFormat, kSubFloat) != 0;
  DWORD task = 0;
  HANDLE mm = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
  if (FAILED(ac->Start())) { fail("Capture would not start."); cleanup(); return; }
  ready_ = true;

  std::vector<float> st;
  double phase = 0, lastL = 0, lastR = 0;
  while (running_) {
    UINT32 packet = 0;
    if (FAILED(cc->GetNextPacketSize(&packet))) break;
    if (packet == 0) { Sleep(4); continue; }
    BYTE* data = nullptr; UINT32 frames = 0; DWORD fl = 0; UINT64 devPos = 0, qpc = 0;
    if (FAILED(cc->GetBuffer(&data, &frames, &fl, &devPos, &qpc))) break;
    // 1) to interleaved stereo float at the capture rate
    std::vector<float> in((size_t)frames * 2, 0.f);
    if (!(fl & AUDCLNT_BUFFERFLAGS_SILENT)) {
      for (UINT32 i = 0; i < frames; i++)
        for (int k = 0; k < 2; k++) {
          int c = k < ch ? k : 0;
          float v = 0;
          if (isFloat && bits == 32) v = ((float*)data)[i * ch + c];
          else if (bits == 16) v = ((int16_t*)data)[i * ch + c] / 32768.f;
          else if (bits == 32) v = ((int32_t*)data)[i * ch + c] / 2147483648.f;
          in[i * 2 + k] = v;
        }
    }
    cc->ReleaseBuffer(frames);
    // 2) to 48 kHz (linear) when the PC mixes at another rate
    std::vector<float>* out = &in;
    std::vector<float> rs;
    if (rate != 48000) {
      double step = (double)rate / 48000.0;
      while (phase < frames) {
        int i0 = (int)phase; double f = phase - i0;
        int i1 = i0 + 1;
        float l1 = i1 < (int)frames ? in[i1 * 2] : (float)lastL, r1 = i1 < (int)frames ? in[i1 * 2 + 1] : (float)lastR;
        rs.push_back(in[i0 * 2] + (l1 - in[i0 * 2]) * (float)f);
        rs.push_back(in[i0 * 2 + 1] + (r1 - in[i0 * 2 + 1]) * (float)f);
        phase += step;
      }
      phase -= frames;
      lastL = in[(frames - 1) * 2]; lastR = in[(frames - 1) * 2 + 1];
      out = &rs;
    }
    double pk = 0;
    for (size_t i = 0; i < out->size(); i += 8) pk = std::max(pk, (double)std::fabs((*out)[i]));
    peak_ = pk;
    // qpc is in 100 ns units on the same clock as usc::nowNs(); sound leaves the speaker a little later.
    uint64_t captured = (fl & AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR) || qpc == 0 ? usc::nowNs() : (uint64_t)qpc * 100;
    host_.pushAudio(out->data(), (int)(out->size() / 2), captured + 10000000, 1);
  }
  if (mm) AvRevertMmThreadCharacteristics(mm);
  cleanup();
}

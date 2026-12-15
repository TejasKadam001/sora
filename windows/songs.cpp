#include "songs.h"

#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mmsystem.h>
#include <cmath>
#include <cstring>

namespace {
template <class T> void rel(T*& p) { if (p) { p->Release(); p = nullptr; } }
std::wstring wide(const std::string& s) {
  if (s.empty()) return L"";
  int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
  std::wstring w(n, 0); MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n); return w;
}
}  // namespace

void SongPlayer::start(std::vector<Song> queue, bool playHere) {
  stop();
  queue_ = std::move(queue); playHere_ = playHere;
  stop_ = false; skip_ = false; running_ = true; current_ = -1; peak_ = 0;
  { std::lock_guard<std::mutex> g(m_); error_.clear(); title_.clear(); }
  delay_.clear(); startNs_ = 0; framesOut_ = 0;
  th_ = std::thread([this] { run(); });
  out_ = std::thread([this] { playLoop(); });
}
void SongPlayer::stop() {
  stop_ = true;
  if (th_.joinable()) th_.join();
  if (out_.joinable()) out_.join();
  running_ = false; current_ = -1; peak_ = 0;
}

void SongPlayer::run() {
  CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  MFStartup(MF_VERSION);
  for (int i = 0; i < (int)queue_.size() && !stop_; i++) {
    current_ = i; skip_ = false;
    { std::lock_guard<std::mutex> g(m_); title_ = queue_[i].title; }
    if (!decode(queue_[i].uri)) { std::lock_guard<std::mutex> g(m_); if (error_.empty()) error_ = "Can't play " + queue_[i].title + "."; }
  }
  MFShutdown();
  CoUninitialize();
  running_ = false;
}

// 10 ms of audio at a time, paced to real time so the speakers get it as it plays.
bool SongPlayer::decode(const std::string& uri) {
  IMFSourceReader* rd = nullptr;
  IMFMediaType* want = nullptr;
  if (FAILED(MFCreateSourceReaderFromURL(wide(uri).c_str(), nullptr, &rd)) || !rd) return false;
  rd->SetStreamSelection((DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
  rd->SetStreamSelection((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, TRUE);
  MFCreateMediaType(&want);
  want->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
  want->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
  want->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
  want->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
  want->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
  want->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4);
  want->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 192000);
  want->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
  bool ok = SUCCEEDED(rd->SetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, nullptr, want));
  rel(want);
  if (!ok) { rel(rd); return false; }
  std::vector<int16_t> pending;
  const size_t chunk = 480 * 2;
  while (!stop_ && !skip_) {
    DWORD idx = 0, fl = 0; LONGLONG ts = 0; IMFSample* s = nullptr;
    if (FAILED(rd->ReadSample((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, &idx, &fl, &ts, &s))) break;
    if (fl & MF_SOURCE_READERF_ENDOFSTREAM) { rel(s); break; }
    if (!s) continue;
    IMFMediaBuffer* b = nullptr; BYTE* data = nullptr; DWORD len = 0;
    if (SUCCEEDED(s->ConvertToContiguousBuffer(&b)) && SUCCEEDED(b->Lock(&data, nullptr, &len))) {
      pending.insert(pending.end(), (int16_t*)data, (int16_t*)(data + len));
      b->Unlock();
    }
    rel(b); rel(s);
    size_t off = 0;
    while (pending.size() - off >= chunk && !stop_ && !skip_) {
      if (startNs_ == 0 || usc::nowNs() > startNs_ + framesOut_ * 1000000000ull / 48000 + 500000000ull) { startNs_ = usc::nowNs(); framesOut_ = 0; }   // after a stall, restart the clock
      uint64_t due = startNs_ + framesOut_ * 1000000000ull / 48000;
      while (usc::nowNs() + 2000000 < due && !stop_ && !skip_) usc::sleepMs(2);
      float f[chunk]; double pk = 0;
      for (size_t i = 0; i < chunk; i++) { f[i] = pending[off + i] / 32768.f; if (i % 6 == 0) pk = std::max(pk, (double)std::fabs(f[i])); }
      peak_ = pk;
      host_.pushAudio(f, 480, usc::nowNs(), 0);       // songs: heard "now" on the host; every speaker adds the delay
      if (playHere_) {
        std::lock_guard<std::mutex> g(qm_);
        delay_.push_back({usc::nowNs() + (uint64_t)(host_.bufferMs() * 1e6) - 30000000ull, std::vector<int16_t>(pending.begin() + off, pending.begin() + off + chunk)});
      }
      off += chunk; framesOut_ += 480;
    }
    pending.erase(pending.begin(), pending.begin() + off);
  }
  rel(rd);
  return true;
}

// This PC's own copy, delayed by the same amount the speakers wait.
void SongPlayer::playLoop() {
  HWAVEOUT wo = nullptr;
  WAVEFORMATEX fmt{}; fmt.wFormatTag = WAVE_FORMAT_PCM; fmt.nChannels = 2; fmt.nSamplesPerSec = 48000; fmt.wBitsPerSample = 16;
  fmt.nBlockAlign = 4; fmt.nAvgBytesPerSec = 192000;
  if (waveOutOpen(&wo, WAVE_MAPPER, &fmt, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) wo = nullptr;
  const int N = 24;
  std::vector<WAVEHDR> hdr(N); std::vector<std::vector<int16_t>> buf(N);
  for (auto& h : hdr) { memset(&h, 0, sizeof h); h.dwFlags = WHDR_DONE; }
  int next = 0;
  while (!stop_) {
    Chunk c; bool have = false;
    { std::lock_guard<std::mutex> g(qm_); if (!delay_.empty() && delay_.front().due <= usc::nowNs() + 2000000) { c = std::move(delay_.front()); delay_.erase(delay_.begin()); have = true; } }
    if (!have) { usc::sleepMs(2); continue; }
    if (!wo) continue;
    WAVEHDR& h = hdr[next];
    if (!(h.dwFlags & WHDR_DONE)) continue;   // all buffers busy: drop this 10 ms rather than fall behind
    if (h.dwFlags & WHDR_PREPARED) waveOutUnprepareHeader(wo, &h, sizeof h);
    buf[next] = std::move(c.pcm);
    h.lpData = (LPSTR)buf[next].data(); h.dwBufferLength = (DWORD)(buf[next].size() * 2); h.dwFlags = 0;
    waveOutPrepareHeader(wo, &h, sizeof h);
    waveOutWrite(wo, &h, sizeof h);
    next = (next + 1) % N;
  }
  if (wo) { waveOutReset(wo); for (auto& h : hdr) if (h.dwFlags & WHDR_PREPARED) waveOutUnprepareHeader(wo, &h, sizeof h); waveOutClose(wo); }
}

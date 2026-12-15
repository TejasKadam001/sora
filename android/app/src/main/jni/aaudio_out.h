// Android speaker output through AAudio in LOW_LATENCY + EXCLUSIVE mode (the "MMAP" fast path that goes
// almost straight to the audio hardware). Falls back to shared mode automatically on phones that lack it.
#pragma once
#include <aaudio/AAudio.h>
#include <atomic>
#include <string>
#include "usc.h"

class AAudioOut {
 public:
  explicit AAudioOut(usc::Receiver& rx) : rx_(rx), hc_(48000) {}
  ~AAudioOut() { stop(); }
  bool start(std::string& err);
  void stop();
  bool failed() const { return failed_; }
  std::string description() const { return desc_; }

 private:
  static aaudio_data_callback_result_t onData(AAudioStream*, void* user, void* data, int32_t frames);
  static void onError(AAudioStream*, void* user, aaudio_result_t);
  aaudio_data_callback_result_t render(float* out, int32_t frames);
  usc::Receiver& rx_;
  usc::HeardClock hc_;
  AAudioStream* stream_ = nullptr;
  std::atomic<bool> failed_{false};
  int64_t frame_ = 0;
  int rate_ = 48000, burst_ = 0, calls_ = 0, lastXrun_ = 0;
  std::string desc_;
};

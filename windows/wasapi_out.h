// Low-latency Windows speaker output (WASAPI). Documented, supported Windows APIs only:
//  * IAudioClient3 "low-latency shared mode": asks Windows for its smallest mixing buffer (often ~2.7 ms instead of 10 ms).
//    Nothing about the system is changed and other apps keep working.
//  * Optional "exclusive mode": talks straight to the sound card with the smallest buffer. Other apps are muted
//    on that speaker only while Universal SyncCast is joined; closing the app gives the speaker back.
//  * MMCSS "Pro Audio" thread priority — the standard way audio apps get steady timing.
#pragma once
#include <atomic>
#include <string>
#include <thread>
#include "../core/usc.h"

class WasapiOut {
 public:
  WasapiOut(usc::Receiver& rx, bool exclusive) : rx_(rx), exclusive_(exclusive) {}
  ~WasapiOut() { stop(); }
  bool start(std::string& err);
  void stop();
  bool failed() const { return failed_; }
  std::string description() const { return desc_; }

 private:
  void run(std::string* errOut);
  usc::Receiver& rx_;
  bool exclusive_;
  std::thread th_;
  std::atomic<bool> running_{false}, failed_{false}, ready_{false};
  void* stopEvent_ = nullptr;
  std::string desc_, err_;
};

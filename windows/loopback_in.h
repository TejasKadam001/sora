// Captures what this PC is playing (WASAPI loopback, a documented Windows feature) and hands it to the host.
// Whole PC, or just one app (Windows 10 build 20348+ / Windows 11, "process loopback").
// Nothing is installed and no driver is touched; the PC keeps playing normally.
#pragma once
#include <atomic>
#include <string>
#include <thread>
#include "../core/usc.h"

class LoopbackIn {
 public:
  // pid 0 = everything the PC plays; lineIn = the default recording device (a cable into the line-in or a USB adapter, or the microphone) instead
  explicit LoopbackIn(usc::Host& host, unsigned long pid = 0, bool lineIn = false) : host_(host), pid_(pid), lineIn_(lineIn) {}
  ~LoopbackIn() { stop(); }
  bool start(std::string& err);
  void stop();
  double peak() const { return peak_; }

 private:
  void run();
  usc::Host& host_;
  unsigned long pid_;  // 0 = everything the PC plays
  bool lineIn_;
  std::thread th_;
  std::atomic<bool> running_{false}, failed_{false}, ready_{false};
  std::atomic<double> peak_{0};
  std::string err_;
};

// Plays web links and files and sends them to every speaker in the zones that take songs. This PC plays them too,
// a little later (the same delay the speakers have), so it stays in step. Uses Windows Media Foundation (built in):
// mp3, aac, m4a, wav, wma, flac on recent Windows, from a file or an http(s) link.
#pragma once
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "../core/usc.h"

struct Song { std::string uri, title; };

class SongPlayer {
 public:
  explicit SongPlayer(usc::Host& host) : host_(host) {}
  ~SongPlayer() { stop(); }
  void start(std::vector<Song> queue, bool playHere);
  void stop();
  void skip() { skip_ = true; }
  bool running() const { return running_; }
  int current() const { return current_; }
  std::string title() const { std::lock_guard<std::mutex> g(m_); return title_; }
  std::string error() const { std::lock_guard<std::mutex> g(m_); return error_; }
  double peak() const { return peak_; }

 private:
  void run();
  void playLoop();
  bool decode(const std::string& uri);
  usc::Host& host_;
  std::vector<Song> queue_;
  bool playHere_ = true;
  std::thread th_, out_;
  std::atomic<bool> running_{false}, stop_{false}, skip_{false};
  std::atomic<int> current_{-1};
  std::atomic<double> peak_{0};
  mutable std::mutex m_;
  std::string title_, error_;
  std::mutex qm_;
  struct Chunk { uint64_t due; std::vector<int16_t> pcm; };
  std::vector<Chunk> delay_;
  uint64_t startNs_ = 0, framesOut_ = 0;
};

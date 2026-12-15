#include "aaudio_out.h"
#include <time.h>
#include <cstdio>

bool AAudioOut::start(std::string& err) {
  stop();
  failed_ = false; frame_ = 0; calls_ = 0; lastXrun_ = 0;
  AAudioStreamBuilder* b = nullptr;
  if (AAudio_createStreamBuilder(&b) != AAUDIO_OK) { err = "Audio is not available."; return false; }
  AAudioStreamBuilder_setDirection(b, AAUDIO_DIRECTION_OUTPUT);
  AAudioStreamBuilder_setPerformanceMode(b, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
  AAudioStreamBuilder_setSharingMode(b, AAUDIO_SHARING_MODE_EXCLUSIVE);
  AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_FLOAT);
  AAudioStreamBuilder_setChannelCount(b, 2);
  AAudioStreamBuilder_setSampleRate(b, 48000);
  AAudioStreamBuilder_setDataCallback(b, onData, this);
  AAudioStreamBuilder_setErrorCallback(b, onError, this);
  aaudio_result_t r = AAudioStreamBuilder_openStream(b, &stream_);
  if (r != AAUDIO_OK) {   // some phones refuse exclusive: ask again for shared
    AAudioStreamBuilder_setSharingMode(b, AAUDIO_SHARING_MODE_SHARED);
    r = AAudioStreamBuilder_openStream(b, &stream_);
  }
  AAudioStreamBuilder_delete(b);
  if (r != AAUDIO_OK) { err = std::string("Could not open the speaker: ") + AAudio_convertResultToText(r); stream_ = nullptr; return false; }

  rate_ = AAudioStream_getSampleRate(stream_);
  burst_ = AAudioStream_getFramesPerBurst(stream_);
  AAudioStream_setBufferSizeInFrames(stream_, burst_ * 2);   // smallest safe size; grows by itself if the phone glitches
  hc_ = usc::HeardClock(rate_);
  bool fast = AAudioStream_getPerformanceMode(stream_) == AAUDIO_PERFORMANCE_MODE_LOW_LATENCY;
  bool excl = AAudioStream_getSharingMode(stream_) == AAUDIO_SHARING_MODE_EXCLUSIVE;
  char d[160];
  snprintf(d, sizeof d, "%s, %s: %d-frame burst (%.1f ms) at %d Hz", fast ? "Low-latency" : "Standard", excl ? "exclusive" : "shared", burst_, burst_ * 1000.0 / rate_, rate_);
  desc_ = d;
  if (AAudioStream_requestStart(stream_) != AAUDIO_OK) { err = "The speaker would not start."; stop(); return false; }
  return true;
}

void AAudioOut::stop() {
  if (!stream_) return;
  AAudioStream_requestStop(stream_);
  AAudioStream_close(stream_);
  stream_ = nullptr;
}

void AAudioOut::onError(AAudioStream*, void* user, aaudio_result_t) {
  static_cast<AAudioOut*>(user)->failed_ = true;   // headphones plugged in, etc. — the app reopens the speaker
}

aaudio_data_callback_result_t AAudioOut::onData(AAudioStream*, void* user, void* data, int32_t frames) {
  return static_cast<AAudioOut*>(user)->render(static_cast<float*>(data), frames);
}

aaudio_data_callback_result_t AAudioOut::render(float* out, int32_t n) {
  int64_t now = (int64_t)usc::nowNs();
  int64_t est;
  int64_t pos = 0, t = 0;
  if (AAudioStream_getTimestamp(stream_, CLOCK_MONOTONIC, &pos, &t) == AAUDIO_OK && t > 0)
    est = t + (int64_t)((double)(frame_ - pos) * 1e9 / rate_);            // exact: the hardware's own frame/time pair
  else
    est = now + (int64_t)((double)(frame_ - AAudioStream_getFramesRead(stream_)) * 1e9 / rate_);   // before the first timestamp
  int64_t heard = hc_.update(frame_, est);
  rx_.render(out, n, heard, rate_);
  frame_ += n;
  if (++calls_ % 64 == 0) {
    rx_.setOutputLatencyNs(heard > now ? heard - now : 0);
    int x = AAudioStream_getXRunCount(stream_);   // phone glitched: give it one more burst of headroom
    if (x > lastXrun_ && x > 0) {
      lastXrun_ = x;
      int cur = AAudioStream_getBufferSizeInFrames(stream_);
      if (cur < burst_ * 8) AAudioStream_setBufferSizeInFrames(stream_, cur + burst_);
    }
  }
  return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

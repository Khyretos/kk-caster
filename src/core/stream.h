// One stream: starts it, keeps it going, and tells how it is doing.
#pragma once
#include <gst/gst.h>

#include <atomic>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "core/config.h"
#include "core/pipeline.h"
#include "platform/platform.h"

namespace kk {

enum class State {
  Stopped,
  Asking,    // the system asks the person which screen to show
  Starting,
  Live,      // data is really moving
  Waiting,   // running, but nothing comes in
  Retrying,  // it broke, a new try follows
  Failed,    // it broke, and trying again won't help
};

struct Frame {
  int width = 0, height = 0;
  std::vector<uint8_t> bgra;
};

enum class View { Off, Small, Large, Full };  // Full: as large as the stream itself

struct Stats {
  double kbps = 0;
  double fps = 0;
  int64_t lost = 0;       // packets that never came, receiving only
  double level = 0;       // sound, 0 to 1
  double seconds = 0;     // since it went live
  std::deque<float> history;  // kbps, one point per second
};

class Stream {
 public:
  explicit Stream(StreamConfig c);
  ~Stream();
  Stream(const Stream&) = delete;
  Stream& operator=(const Stream&) = delete;

  const StreamConfig& config() const { return cfg_; }
  void setConfig(StreamConfig c);  // restarts when it is running

  void setAutoStart(bool on) { cfg_.autoStart = on; }  // for next time; doesn't touch a running stream
  void forgetScreen() { cfg_.restoreToken.clear(); }   // the next start asks which screen again

  void start();
  void stop();
  // Call this often while running; moves the state along. Returns true when something visible changed.
  bool tick();

  State state() const { return state_; }
  bool running() const { return state_ != State::Stopped && state_ != State::Failed; }
  const std::string& message() const { return message_; }  // one sentence for people
  const std::string& encoderLabel() const { return encoder_; }
  // What it records or plays on while it runs. Empty label: not known.
  const SoundPick& sound() const { return sound_; }
  const Stats& stats() const { return stats_; }

  void setView(View v);
  bool takeFrame(Frame& out);  // the newest picture, once
  void setMeter(bool on);

  // True once when something worth saving changed (the restore token).
  bool takeDirty() { return std::exchange(dirty_, false); }

 private:
  struct Tap;  // what the GStreamer threads write to
  void launch();
  bool tryLaunch(std::string& error);
  void teardown();
  void broke(const std::string& forPeople, bool worthRetrying);
  void applyView();
  void repeatPicture();
  void set(State s, std::string message = {});

  StreamConfig cfg_;
  State state_ = State::Stopped;
  std::string message_, encoder_;
  Stats stats_;
  View view_ = View::Off;
  bool meter_ = false, dirty_ = false;

  std::unique_ptr<ScreenRequest> request_;
  std::unique_ptr<ScreenGrant> grant_;
  std::unique_ptr<VirtualDevice> device_;
  SoundPick sound_;
  bool heard_ = false;  // the sound of a virtual microphone also goes to the speakers
  std::vector<Plan> plans_;
  size_t plan_ = 0;
  GstElement* pipe_ = nullptr;
  std::shared_ptr<Tap> tap_;

  double launchedAt_ = 0, liveSince_ = 0, lastSecond_ = 0, lastKey_ = 0, retryAt_ = 0;
  std::string lastWarning_;  // and when it was written down
  double warnedAt_ = 0;
  int retries_ = 0;
  uint64_t bytesSeen_ = 0, framesSeen_ = 0, framesAtKey_ = 0;
  bool everLive_ = false;
};

double nowSeconds();
// Stopping can take a moment, so it happens on another thread. Call before the program ends.
void waitForStops();

}  // namespace kk

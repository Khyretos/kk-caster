// What differs per system. Each function has one version per system, chosen by CMake.
#pragma once
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "core/pipeline.h"

namespace kk {

// ---- Screen ---------------------------------------------------------------
// Permission to record one screen or window. Destroying it ends the recording.
class ScreenGrant {
 public:
  virtual ~ScreenGrant() = default;
  // A source for a new pipeline. Every pipeline needs its own.
  virtual ScreenSource open(std::string& error) = 0;
};

struct ScreenAnswer {
  std::unique_ptr<ScreenGrant> grant;  // empty: refused or failed
  std::string restoreToken;            // to skip the question next time, may be empty
  std::string error;                   // for people; empty when the person simply said no
};

class ScreenRequest {
 public:
  virtual ~ScreenRequest() = default;  // destroying it withdraws the question
};

// Asks which screen or window to show. `done` and `closed` are called on the main thread (see post()).
// `closed`: the person ended the recording from the desktop itself.
std::unique_ptr<ScreenRequest> askForScreen(const StreamConfig& c, std::function<void(ScreenAnswer)> done,
                                            std::function<void()> closed);
// True when the app picks the screen by number because the system has no window for it.
bool screenChosenByNumber();

// ---- Sound ----------------------------------------------------------------
struct AudioDevice {
  std::string id;
  std::string label;
};
std::vector<AudioDevice> listAudioDevices(bool inputs);

// What a stream should record or play on.
struct SoundPick {
  std::string id;       // empty: leave it to the system
  std::string label;    // for people, may be empty
  bool missing = false; // a device was chosen, but it isn't there, so this is another one
  std::string problem;  // for people: why there is none
};
// `chosen` empty: the system's default. Never one of our own virtual microphones, unless it was
// chosen: what another computer sends would go straight back to it.
SoundPick pickInput(const std::string& chosen);
// The same for what comes in: never a virtual speaker of ours, because that is sent on.
SoundPick pickOutput(const std::string& chosen);
bool isOwnDevice(const std::string& name);

bool virtualDevicesSupported();
// A device made for one stream; it's gone when this object is.
class VirtualDevice {
 public:
  virtual ~VirtualDevice() = default;
  // What our own pipeline has to record from or play to. Empty: whatever it normally uses.
  virtual std::string streamDevice() const = 0;
  // What our stream has to carry as "object.path", so that it is found whatever its name is.
  virtual std::string streamMark() const = 0;
  virtual bool working() const = 0;  // false: the sound system went away, and the device with it
};
struct VirtualDeviceWish {
  std::string name;
  bool microphone;  // other programs can record it. Otherwise: a speaker other programs can play to
  int channels;
  bool alsoSpeakers;   // microphone only: the stream is heard as well
};
std::unique_ptr<VirtualDevice> makeVirtualDevice(const VirtualDeviceWish& wish, std::string& error);

// ---- Main thread ----------------------------------------------------------
// Runs `f` on the main thread soon. Safe from any thread.
void post(std::function<void()> f);
// Runs what was posted. Called by the main loop.
void runPosted();
// Set once by the main loop; called from any thread when there is something to do or show.
void setWaker(std::function<void()> wake);
void wake();

}  // namespace kk

// Turns a stream into GStreamer pipelines. Only text in, text out, so it can be tested without a screen.
#pragma once
#include <functional>
#include <string>
#include <vector>

#include "core/config.h"

namespace kk {

// Where the picture of a screen comes from. Filled in by the platform code.
struct ScreenSource {
  enum class Type { PipeWire, X11, Windows, Mac, Test } type = Type::Test;
  int fd = -1;        // PipeWire: the connection the portal gave us
  unsigned node = 0;  // PipeWire: which screen or window
};

// One way to run a stream. Names used in every description:
//   src        what brings data in          sink    what takes it out
//   pay        makes network packets out of the data, sending only
//   venc       the video encoder
//   level      sound level messages
//   pvalve, pgate, pcaps, psink   the live view; nothing passes the closed valve
struct Plan {
  std::string description;
  std::string encoderLabel;  // for people, e.g. "Graphics card (VA-API)"
  bool hardware = false;
};

using HasElement = std::function<bool(const char*)>;
bool gstHasElement(const char* name);

// Best first. The next one is for when the one before it doesn't start on this computer.
std::vector<Plan> plansFor(const StreamConfig& c, const ScreenSource& src, const HasElement& has = gstHasElement);

struct EncoderChoice {
  const char* id;
  const char* label;
};
// The encoders this computer has the GStreamer parts for, "auto" first.
std::vector<EncoderChoice> availableEncoders(const HasElement& has = gstHasElement);

// The caps of an incoming stream; `payload` below 0 leaves the number out.
std::string incomingCaps(const StreamConfig& c, int payload);

// A session description other players (VLC, ffplay, mpv) can open to receive this stream.
std::string sdpFor(const StreamConfig& c);

}  // namespace kk

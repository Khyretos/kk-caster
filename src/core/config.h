// What a stream is, and where the list of streams is kept.
#pragma once
#include <string>
#include <vector>

namespace kk {

enum class Kind { SendScreen, SendSound, ReceiveSound, ReceiveScreen };

inline bool isVideo(Kind k) { return k == Kind::SendScreen || k == Kind::ReceiveScreen; }
inline bool isSend(Kind k) { return k == Kind::SendScreen || k == Kind::SendSound; }

struct StreamConfig {
  std::string id;  // stable, never shown
  Kind kind = Kind::SendScreen;
  std::string name;
  std::string host;  // send: where to. receive: address to listen on, empty = all
  int port = 5010;
  bool autoStart = false;

  // Picture
  int width = 1920, height = 1080;  // 0 x 0 = the size of the source
  int fps = 60;
  int videoKbps = 20000;
  std::string encoder = "auto";  // auto, x264, va, nv, qsv, amf, mf, vt
  std::string speedPreset = "ultrafast";
  std::string tune = "zerolatency";
  std::string profile = "high";
  std::string rateControl = "cbr";  // cbr, vbr, cqp
  int quality = 20;                 // cqp only, lower is better
  bool showCursor = true;
  int screenIndex = 0;        // Windows, macOS and X11; Wayland asks with its own window
  std::string restoreToken;   // lets the portal skip the question next time

  // Sound
  std::string codec = "opus";  // opus, aac
  int audioKbps = 128;
  int channels = 2;
  int sampleRate = 48000;
  std::string opusMode = "audio";  // audio, voip, lowdelay
  std::string device;              // empty = the system's default
  bool virtualDevice = false;      // send: a speaker apps can play to. receive: a microphone
  std::string virtualName;
  bool alsoSpeakers = false;       // receive with a virtual microphone: hear it as well
  int outputDelayMs = 0;           // how much sound the sound system keeps, 0 = automatic
  int latencyMs = 0;               // how much goes there or comes from there at once, 0 = automatic

  // Network
  int delayMs = 40;      // receive: how long to wait for late packets
  int socketBuffer = 0;  // bytes, 0 = automatic

  // The test mode only, never saved: a made-up picture or tone, and nothing on the speakers
  bool madeUp = false;
};

// A colour set the user made, as 0xRRGGBB.
struct OwnColors {
  unsigned background = 0x0c0917, cards = 0x1c1329, text = 0xffffff, lines = 0x5c398e;
  unsigned accent = 0xf3941f, live = 0xf3941f, glow = 0xbf4eff;
};

struct Settings {
  std::string theme = "system";  // system, kompas-dark, dark, kompas-light, light, own
  OwnColors own;
  bool hasOwn = false;  // the user changed them at least once
  bool motion = true;
  bool trayHintShown = false;
  std::vector<std::string> recentHosts;  // newest first
};

struct Store {
  Settings settings;
  std::vector<StreamConfig> streams;
  // Just taken over from Qt-Caster. Don't start these by themselves yet: Qt-Caster may still be
  // running, and two programs can't listen on the same port.
  bool imported = false;
};

std::string newId();
// A name every sound system accepts: letters, digits, - and _.
std::string safeName(std::string name);
// What other programs see when the stream makes a device of its own.
std::string deviceName(const StreamConfig& c);
StreamConfig defaults(Kind kind);

// First problem in plain words, or empty when the settings can be used.
std::string problemWith(const StreamConfig& c);

// Brings numbers from a file or a form back to what the pipeline accepts.
void clamp(StreamConfig& c);

std::string storeToJson(const Store& s);
bool storeFromJson(const std::string& text, Store& out);

// The saved-streams.json of Qt-Caster, the version before this one.
std::vector<StreamConfig> importQtCaster(const std::string& text);

std::string configDir();
// Reads the store. The first time it takes over the pinned streams of Qt-Caster.
// `note` gets a sentence for the user when something worth knowing happened.
Store loadStore(const std::string& dir, std::string& note);
bool saveStore(const std::string& dir, const Store& s);

}  // namespace kk

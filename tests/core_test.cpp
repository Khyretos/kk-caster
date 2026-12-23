// Tests without a screen, a sound card or a window.
#include <glib.h>
#include <glib/gstdio.h>
#ifndef _WIN32
#include <sys/wait.h>
#include <unistd.h>
#endif

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "core/config.h"
#include "core/crash.h"
#include "core/log.h"
#include "core/pipeline.h"

using namespace kk;

static int failures = 0;
#define CHECK(x) \
  do { \
    if (!(x)) { \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #x); \
      ++failures; \
    } \
  } while (0)

static bool contains(const std::string& a, const std::string& b) { return a.find(b) != std::string::npos; }

static void settingsSurviveSaving() {
  Store s;
  s.settings.theme = "own";
  s.settings.hasOwn = true;
  s.settings.own.live = 0x12ab00;
  s.settings.recentHosts = {"studio.local"};
  StreamConfig a = defaults(Kind::ReceiveSound);
  a.name = "Mic \"left\" \xc3\xa9";
  a.port = 5001;
  a.virtualDevice = a.alsoSpeakers = a.autoStart = true;
  a.virtualName = "Virtual-Mic";
  StreamConfig b = defaults(Kind::SendScreen);
  b.host = "studio.local";
  b.width = b.height = 0;
  b.restoreToken = "abc";
  s.streams = {a, b};
  Store r;
  CHECK(storeFromJson(storeToJson(s), r));
  CHECK(storeToJson(r) == storeToJson(s));
  CHECK(r.streams.size() == 2 && r.streams[0].name == a.name && r.streams[0].alsoSpeakers && r.streams[1].width == 0);
}

static void damagedSettings() {
  Store r;
  // Copied by hand: every stream still needs a number of its own
  CHECK(storeFromJson(R"({"streams":[{"kind":"send-sound","id":"a"},{"kind":"send-sound","id":"a"},{"kind":"send-sound","id":""}]})", r));
  CHECK(r.streams.size() == 3 && r.streams[0].id == "a" && r.streams[1].id != "a" && !r.streams[2].id.empty() && r.streams[1].id != r.streams[2].id);
  CHECK(!storeFromJson("", r));
  CHECK(!storeFromJson("[1,2", r));
  CHECK(!storeFromJson("[]", r));
  CHECK(storeFromJson(R"({"streams":[3,{"kind":"nonsense"},{"kind":"send-screen","port":"x","fps":1e300,"width":641,"height":361,"encoder":"evil ! filesink"}]})", r));
  CHECK(r.streams.size() == 1);
  CHECK(r.streams[0].port == 5010 && r.streams[0].fps == 240 && r.streams[0].width == 640 && r.streams[0].encoder == "auto");
}

static void takesOverQtCaster() {
  auto v = importQtCaster(R"({
    "Game":{"type":"Video","name":"Game","config":{"host":"192.0.2.10","port":5010,"width":2560,"height":1440,"bitrate":30000,
      "encoder":"vaapih264enc","rateControl":"vbr","qualityLevel":22}},
    "Mic-In":{"type":"Audio","name":"Mic-In","config":{"direction":"incoming","host":"0.0.0.0","port":5001,"codec":"opus","bitrate":128,
      "channels":2,"sampleRate":48000,"virtualSink":true,"virtualSinkName":"Virtual-Mic","latencyTime":1,"bufferTime":2000,"bufferSize":4096}},
    "Music-Out":{"type":"Audio","name":"Music-Out","config":{"direction":"outgoing","host":"192.0.2.10","port":5003,"codec":"opus","opusApplication":"voip"}}
  })");
  CHECK(v.size() == 3);
  if (v.size() != 3) return;
  CHECK(v[0].kind == Kind::SendScreen && v[0].encoder == "va" && v[0].videoKbps == 30000 && v[0].width == 2560 && v[0].autoStart);
  CHECK(v[1].kind == Kind::ReceiveSound && v[1].name == "Mic-In" && v[1].port == 5001 && v[1].host.empty());
  CHECK(v[1].virtualDevice && v[1].virtualName == "Virtual-Mic" && v[1].alsoSpeakers);
  CHECK(v[1].outputDelayMs == 0 && v[1].socketBuffer == 0);
  CHECK(v[2].kind == Kind::SendSound && v[2].host == "192.0.2.10" && v[2].port == 5003 && v[2].opusMode == "voip");
  CHECK(importQtCaster("not json").empty());
}

static void addresses() {
  StreamConfig c = defaults(Kind::SendSound);
  CHECK(!problemWith(c).empty());
  for (const char* good : {"192.0.2.1", "studio.local", "fe80::1%eth0", "my_pc"}) CHECK((c.host = good, problemWith(c).empty()));
  for (const char* bad : {"a b", "x ! filesink", "a\"b", "http://x"}) CHECK((c.host = bad, !problemWith(c).empty()));
  c.host = "a";
  c.port = 80;
  CHECK(!problemWith(c).empty());
  CHECK(problemWith(defaults(Kind::ReceiveSound)).empty());
}

static void encoderOrder() {
  StreamConfig c = defaults(Kind::SendScreen);
  c.host = "x";
  ScreenSource s;
  s.type = ScreenSource::Type::PipeWire;
  s.node = 42;
  s.fd = 7;
  auto only = [](std::string names) { return [names](const char* e) { return names.find(" " + std::string(e) + " ") != std::string::npos; }; };
  auto p = plansFor(c, s, only(" x264enc "));
  CHECK(p.size() == 1 && !p[0].hardware && contains(p[0].description, "path=42 fd=7"));
  CHECK(contains(p[0].description, "config-interval=-1"));
#if defined(__linux__)
  p = plansFor(c, s, only(" vah264enc vapostproc x264enc "));
  for (const auto& plan : p) CHECK(contains(plan.description, "video/x-raw(ANY),pixel-aspect-ratio=1/1"));  // see screenSource
  CHECK(p.size() == 3 && p[0].hardware && contains(p[0].description, "VAMemory") && p[1].hardware && !p[2].hardware);
  c.encoder = "x264";
  CHECK(plansFor(c, s, only(" vah264enc vapostproc x264enc ")).size() == 1);
  c.encoder = "nv";  // not on this computer, so the processor does it
  p = plansFor(c, s, only(" vah264enc x264enc "));
  CHECK(p.size() == 1 && contains(p[0].description, "x264enc"));
#endif
  CHECK(plansFor(c, s, only(" ")).empty());
}

static void otherPlayers() {
  StreamConfig c = defaults(Kind::SendSound);
  c.codec = "aac";
  CHECK(contains(sdpFor(c), "config=1190"));
  c.codec = "opus";
  CHECK(contains(sdpFor(c), "opus/48000/2"));
  CHECK(contains(incomingCaps(c, 97), "payload=97"));
}

// Every choice in the form has to end up in the pipeline, for each kind of encoder.
static void everyChoiceCounts() {
  StreamConfig c = defaults(Kind::SendScreen);
  c.host = "x", c.videoKbps = 7000, c.fps = 50, c.quality = 33;
  auto text = [&](const char* element) {
    const auto p = plansFor(c, {}, [&](const char* e) { return std::string(e) == element; });
    return p.empty() ? std::string() : p[0].description;
  };
#if defined(_WIN32)
  const std::vector<const char*> encoders{"nvh264enc", "amfh264enc", "qsvh264enc", "mfh264enc", "openh264enc", "x264enc"};
#elif defined(__APPLE__)
  const std::vector<const char*> encoders{"vtenc_h264_hw", "openh264enc", "x264enc"};
#else
  const std::vector<const char*> encoders{"nvh264enc", "vah264enc", "vah264lpenc", "qsvh264enc", "openh264enc", "x264enc"};
#endif
  for (const char* e : encoders) {
    c.rateControl = "cbr";
    CHECK(contains(text(e), std::string(e) + " name=venc") && contains(text(e), "bitrate=7000") && contains(text(e), "=100"));  // a key frame every 2 seconds
    c.rateControl = "cqp";
    const std::string s = e;
    if (s != "openh264enc" && s != "mfh264enc" && s != "vtenc_h264_hw") CHECK(contains(text(e), "=33") && !contains(text(e), "bitrate="));
  }
  CHECK(contains(text("openh264enc"), "profile=baseline"));
#ifdef _WIN32
  c.rateControl = "vbr";
  CHECK(contains(text("mfh264enc"), "rc-mode=pcvbr"));  // it has a name of its own for this
  c.rateControl = "cqp";
#endif
  c.quality = 0;
  CHECK(contains(text("x264enc"), "quantizer=0") && !contains(text("x264enc"), "profile="));  // no loss: that is a profile of its own
#if !defined(__APPLE__)
  CHECK(contains(text("qsvh264enc"), "qp-i=1 "));  // 0 would let the driver choose
#endif

  // The two times of the sound system, for sending and for receiving
  for (Kind k : {Kind::SendSound, Kind::ReceiveSound}) {
    StreamConfig t = defaults(k);
    t.host = isSend(k) ? "x" : "";
    auto times = [&](int buffer, int latency) { return t.outputDelayMs = buffer, t.latencyMs = latency, plansFor(t, {})[0].description; };
    CHECK(contains(times(200, 40), " buffer-time=200000 latency-time=40000"));
    CHECK(contains(times(120, 0), " buffer-time=120000 latency-time=20000"));
    CHECK(contains(times(0, 100), " buffer-time=200000 latency-time=100000"));
    CHECK(contains(times(20, 300), " buffer-time=20000 latency-time=20000"));  // never more at once than there is room for
#if defined(__linux__)
    CHECK(contains(times(0, 0), " buffer-time=60000 latency-time=10000"));
#else
    CHECK(!contains(times(0, 0), "buffer-time="));
#endif
  }

  ScreenSource s;
  c.showCursor = false, c.screenIndex = 2;
  auto from = [&](ScreenSource::Type t, const std::function<bool(const char*)>& has) { return s.type = t, plansFor(c, s, has)[0].description; };
  auto all = [](const char* e) { return std::string(e) == "x264enc" || std::string(e) == "d3d11screencapturesrc"; };
  auto old = [](const char* e) { return std::string(e) == "x264enc"; };
  CHECK(contains(from(ScreenSource::Type::X11, all), "ximagesrc name=src use-damage=false show-pointer=false screen-num=2"));
  CHECK(contains(from(ScreenSource::Type::Windows, all), "d3d11screencapturesrc") && contains(from(ScreenSource::Type::Windows, all), "monitor-index=2 show-cursor=false"));
  CHECK(contains(from(ScreenSource::Type::Windows, old), "gdiscreencapsrc name=src cursor=false monitor=2"));
  CHECK(contains(from(ScreenSource::Type::Mac, all), "avfvideosrc name=src capture-screen=true capture-screen-cursor=false device-index=2"));

  const auto choices = availableEncoders([](const char* e) { return std::string(e) == "x264enc" || std::string(e) == "openh264enc"; });
  CHECK(choices.size() == 2 && std::string(choices[0].id) == "auto" && std::string(choices[1].id) == "x264");  // both do the same job
}

static void surroundSound() {
  StreamConfig c = defaults(Kind::SendSound);
  c.host = "x";
  const std::pair<int, const char*> layouts[] = {{3, "0x7"}, {4, "0x33"}, {5, "0x37"}, {6, "0x3f"}, {7, "0xd0f"}, {8, "0xc3f"}};
  for (auto& [n, mask] : layouts) {
    c.channels = n;
    CHECK(contains(plansFor(c, {})[0].description, "channels=" + std::to_string(n) + ",rate=48000,channel-mask=(bitmask)" + mask + " "));
    CHECK(contains(sdpFor(c), "a=rtpmap:97 multiopus/48000/" + std::to_string(n) + "\na=fmtp:97 num_streams="));
    CHECK(contains(incomingCaps(c, -1), "MULTIOPUS") && contains(incomingCaps(c, -1), "encoding-params=(string)" + std::to_string(n)));
  }
  c.codec = "aac";
  const std::pair<std::pair<int, int>, const char*> configs[] = {{{48000, 2}, "1190"}, {{44100, 2}, "1210"}, {{96000, 1}, "1008"}, {{48000, 8}, "11b8"}, {{48000, 7}, "118004c848002000c44000"}, {{44100, 7}, "1200050848002000c44000"}};
  for (auto& [what, config] : configs) {
    c.sampleRate = what.first, c.channels = what.second;
    CHECK(contains(incomingCaps(c, 96), std::string("config=(string)") + config) && contains(sdpFor(c), std::string("config=") + config));
  }
  c = defaults(Kind::SendScreen);
  c.host = "fe80::1";
  CHECK(contains(sdpFor(c), "IN IP6 ::") && contains(sdpFor(c), "m=video 5010 RTP/AVP 96"));
  for (const char* mode : {"voip", "lowdelay"}) {
    c = defaults(Kind::SendSound), c.host = "x", c.opusMode = mode;
    CHECK(contains(plansFor(c, {})[0].description, std::string(mode) == "voip" ? "audio-type=voice" : "frame-size=10 audio-type=restricted-lowdelay"));
  }
}

struct Folder {
  Folder() {
    gchar* d = g_dir_make_tmp("kk-caster-XXXXXX", nullptr);
    path = d;
    g_free(d);
  }
  ~Folder() {
    std::error_code none;
    std::filesystem::remove_all(path, none);
  }
  void write(const std::string& name, const std::string& text) const {
    std::filesystem::create_directories(std::filesystem::path(path + "/" + name).parent_path());
    std::ofstream(path + "/" + name) << text;
  }
  std::string read(const std::string& name) const {
    std::ifstream f(path + "/" + name);
    return {std::istreambuf_iterator<char>(f), {}};
  }
  std::string path;
};

static void firstStart(const std::string& home) {
  Folder f;
  std::string note;
  CHECK(loadStore(f.path, note).streams.empty() && note.empty());  // nothing to take over

  // Two that send sound: one with a device, one without. The one without is pointed out.
  std::filesystem::create_directories(home + "/Qt-Caster");
  std::ofstream(home + "/Qt-Caster/saved-streams.json") << R"({
    "A":{"type":"Audio","config":{"direction":"outgoing","host":"192.0.2.10","port":5002}},
    "B":{"type":"Audio","config":{"direction":"outgoing","host":"192.0.2.10","port":5003,"sinkDevice":"mic"}},
    "C":{"type":"Audio","config":{"direction":"incoming","port":5001}}})";
  Store s = loadStore(f.path, note);
  CHECK(s.imported && s.streams.size() == 3 && contains(note, "Your 3 pinned streams") && contains(note, "1 has no device chosen"));
  CHECK(saveStore(f.path, s));
  note.clear();
  s = loadStore(f.path, note);
  CHECK(!s.imported && s.streams.size() == 3 && note.empty());  // only once

  f.write("streams.json", "{ broken");
  s = loadStore(f.path, note);
  CHECK(s.streams.empty() && contains(note, "damaged") && f.read("streams.damaged.json") == "{ broken");
  CHECK(!saveStore("/dev/null/nowhere", s));

  g_setenv("KK_CASTER_CONFIG_DIR", "/somewhere", TRUE);
  CHECK(configDir() == "/somewhere");
  g_unsetenv("KK_CASTER_CONFIG_DIR");
  CHECK(contains(configDir(), "kk-caster"));
}

static void logStaysSmall() {
  Folder f;
  logOpen(f.path);
  CHECK(contains(logPath(), "kk-caster.log"));
  logf("hello %d", 42);
  CHECK(contains(f.read("kk-caster.log"), " hello 42\n"));
  const std::string line(4000, 'x');
  for (int i = 0; i < 300; ++i) logf("%s", line.c_str());
  CHECK(std::filesystem::exists(f.path + "/kk-caster.log.1") && std::filesystem::file_size(f.path + "/kk-caster.log") < (1u << 20));
}

static void impossibleSettings() {
  auto is = [](StreamConfig c) { return problemWith(c); };
  StreamConfig c = defaults(Kind::ReceiveSound);
  c.port = 70000;
  CHECK(!is(c).empty());
  c = defaults(Kind::SendScreen);
  c.fps = 100000, c.videoKbps = 1, c.quality = 99, c.width = 5, c.height = 5, c.speedPreset = "x ! y", c.tune = "?", c.profile = "?", c.rateControl = "?", c.encoder = "?";
  clamp(c);
  CHECK(c.fps <= 240 && c.videoKbps >= 100 && c.quality <= 51 && c.width >= 16);
  CHECK(c.speedPreset == "ultrafast" && c.tune == "zerolatency" && c.profile == "high" && c.rateControl == "cbr" && c.encoder == "auto");
  for (int n = 1; n <= 8; ++n) CHECK((c.channels = n, clamp(c), c.channels == n));
  c.videoKbps = 2500, c.quality = 0, c.outputDelayMs = 10000, c.latencyMs = 10000, c.socketBuffer = 4097, clamp(c);
  CHECK(c.videoKbps == 2500 && c.quality == 0 && c.outputDelayMs == 10000 && c.latencyMs == 10000 && c.socketBuffer == 4097);
}

#ifndef _WIN32
static void crashIsRemembered() {
  gchar* dir = g_dir_make_tmp("kk-caster-XXXXXX", nullptr);
  auto run = [&](bool crash) {
    if (const pid_t p = fork(); p > 0) {
      int status = 0;
      waitpid(p, &status, 0);
      return WIFSIGNALED(status) ? -1 : WEXITSTATUS(status);
    }
    const int before = crashedLastTime(dir);
    if (crash) std::abort();
    _exit(before);
  };
  CHECK(run(false) == 0);
  CHECK(run(true) == -1);  // still ends as a crash for the system
  CHECK(run(false) == 1);
  CHECK(run(false) == 0);  // only once
  g_rmdir(dir);
  g_free(dir);
}
#endif

int main() {
#ifndef _WIN32
  crashIsRemembered();
#endif
  Folder home;  // instead of the settings of whoever runs this
  g_setenv("XDG_CONFIG_HOME", home.path.c_str(), TRUE);
  firstStart(home.path);
  everyChoiceCounts();
  surroundSound();
  impossibleSettings();
  settingsSurviveSaving();
  damagedSettings();
  takesOverQtCaster();
  addresses();
  encoderOrder();
  otherPlayers();
  logStaysSmall();
  std::printf(failures ? "%d checks failed\n" : "all checks passed\n", failures);
  return failures != 0;
}

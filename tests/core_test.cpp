// Tests without a screen, a sound card or a window.
#include <glib.h>
#include <glib/gstdio.h>
#ifndef _WIN32
#include <sys/wait.h>
#include <unistd.h>
#endif

#include <cstdio>
#include <cstdlib>
#include <string>

#include "core/config.h"
#include "core/crash.h"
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
  settingsSurviveSaving();
  damagedSettings();
  takesOverQtCaster();
  addresses();
  encoderOrder();
  otherPlayers();
  std::printf(failures ? "%d checks failed\n" : "all checks passed\n", failures);
  return failures != 0;
}

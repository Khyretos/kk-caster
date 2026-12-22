#include "core/config.h"

#include <glib.h>
#include <glib/gstdio.h>

#include <algorithm>
#include <cstdio>
#include <cctype>
#include <nlohmann/json.hpp>

using nlohmann::json;

namespace kk {
namespace {

const std::pair<Kind, const char*> kKinds[] = {
    {Kind::SendScreen, "send-screen"},
    {Kind::SendSound, "send-sound"},
    {Kind::ReceiveSound, "receive-sound"},
    {Kind::ReceiveScreen, "receive-screen"},
};

// A value of the wrong type in a hand-edited file counts as missing.
template <class T>
void read(const json& j, const char* key, T& out) {
  auto it = j.find(key);
  if (it == j.end()) return;
  if constexpr (std::is_same_v<T, bool>) {
    if (it->is_boolean()) out = it->get<bool>();
  } else if constexpr (std::is_same_v<T, int>) {
    if (it->is_number()) out = static_cast<int>(std::clamp(it->get<double>(), -2e9, 2e9));
  } else {
    if (it->is_string()) out = it->get<std::string>();
  }
}

void oneOf(std::string& v, std::initializer_list<const char*> allowed) {
  for (const char* a : allowed)
    if (v == a) return;
  v = *allowed.begin();
}

// The fields, written down once for reading and writing.
template <class C, class F>
void eachField(C& c, F&& f) {
  f("id", c.id), f("name", c.name), f("host", c.host), f("port", c.port), f("autoStart", c.autoStart);
  if (isVideo(c.kind)) {
    f("width", c.width), f("height", c.height), f("fps", c.fps), f("videoKbps", c.videoKbps);
    f("encoder", c.encoder), f("speedPreset", c.speedPreset), f("tune", c.tune), f("profile", c.profile);
    f("rateControl", c.rateControl), f("quality", c.quality), f("showCursor", c.showCursor);
    f("screenIndex", c.screenIndex), f("restoreToken", c.restoreToken);
  } else {
    f("codec", c.codec), f("audioKbps", c.audioKbps), f("channels", c.channels), f("sampleRate", c.sampleRate);
    f("opusMode", c.opusMode), f("device", c.device), f("virtualDevice", c.virtualDevice);
    f("virtualName", c.virtualName), f("alsoSpeakers", c.alsoSpeakers), f("outputDelayMs", c.outputDelayMs);
  }
  f("delayMs", c.delayMs), f("socketBuffer", c.socketBuffer);
}

std::string readFile(const std::string& path) {
  gchar* data = nullptr;
  gsize n = 0;
  if (!g_file_get_contents(path.c_str(), &data, &n, nullptr)) return {};
  std::string s(data, n);
  g_free(data);
  return s;
}

std::string join(const std::string& a, const char* b) {
  gchar* p = g_build_filename(a.c_str(), b, nullptr);
  std::string s(p);
  g_free(p);
  return s;
}

}  // namespace

std::string newId() {
  gchar* u = g_uuid_string_random();
  std::string s(u, 8);
  g_free(u);
  return s;
}

std::string safeName(std::string s) {
  for (char& c : s)
    if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_')) c = '_';
  return s.empty() ? "KK-Caster" : s;
}

std::string deviceName(const StreamConfig& c) { return safeName(c.virtualName.empty() ? c.name : c.virtualName); }

StreamConfig defaults(Kind kind) {
  StreamConfig c;
  c.id = newId();
  c.kind = kind;
  c.port = isVideo(kind) ? 5010 : 5020;
  return c;
}

std::string problemWith(const StreamConfig& c) {
  if (isSend(c.kind) && c.host.empty()) return "Fill in the address of the computer that receives it.";
  for (unsigned char ch : c.host)
    if (!(std::isalnum(ch) || ch == '.' || ch == '-' || ch == ':' || ch == '_' || ch == '%'))
      return "The address can only have letters, numbers, dots, dashes and colons.";
  if (c.port < 1024 || c.port > 65535) return "Choose a port from 1024 to 65535.";
  return {};
}

void clamp(StreamConfig& c) {
  c.port = std::clamp(c.port, 1, 65535);
  if (c.width <= 0 || c.height <= 0) {
    c.width = c.height = 0;
  } else {  // H.264 with 4:2:0 colour needs even sizes
    c.width = std::clamp(c.width, 160, 7680) & ~1;
    c.height = std::clamp(c.height, 90, 4320) & ~1;
  }
  c.fps = std::clamp(c.fps, 1, 240);
  c.videoKbps = std::clamp(c.videoKbps, 500, 200000);
  c.quality = std::clamp(c.quality, 1, 51);
  c.screenIndex = std::clamp(c.screenIndex, 0, 63);
  oneOf(c.encoder, {"auto", "x264", "va", "nv", "qsv", "amf", "mf", "vt"});
  oneOf(c.speedPreset, {"ultrafast", "superfast", "veryfast", "faster", "fast", "medium", "slow", "slower", "veryslow"});
  oneOf(c.tune, {"zerolatency", "none", "film", "animation", "grain", "stillimage", "fastdecode"});
  oneOf(c.profile, {"high", "main", "baseline"});
  oneOf(c.rateControl, {"cbr", "vbr", "cqp"});
  oneOf(c.codec, {"opus", "aac"});
  oneOf(c.opusMode, {"audio", "voip", "lowdelay"});
  c.audioKbps = std::clamp(c.audioKbps, 16, 512);
  c.channels = std::clamp(c.channels, 1, 8);
  if (c.channels == 7) c.channels = 8;  // no channel layout with seven that both codecs share
  if (c.sampleRate != 44100 && c.sampleRate != 96000) c.sampleRate = 48000;
  if (c.codec == "opus") c.sampleRate = 48000;  // the only one of these three that Opus has
  c.outputDelayMs = std::clamp(c.outputDelayMs, 0, 5000);
  c.delayMs = std::clamp(c.delayMs, 0, 5000);
  c.socketBuffer = std::clamp(c.socketBuffer, 0, 64 << 20);
}

namespace {
template <class Colors, class F>
void eachColor(Colors& c, F f) {
  f("background", c.background), f("cards", c.cards), f("text", c.text), f("lines", c.lines);
  f("accent", c.accent), f("live", c.live), f("glow", c.glow);
}
}  // namespace

std::string storeToJson(const Store& s) {
  json j;
  j["version"] = 1;
  j["settings"] = {{"theme", s.settings.theme},
                   {"motion", s.settings.motion},
                   {"trayHintShown", s.settings.trayHintShown},
                   {"recentHosts", s.settings.recentHosts}};
  if (s.settings.hasOwn) {
    json& o = j["settings"]["ownColors"] = json::object();
    eachColor(s.settings.own, [&](const char* key, unsigned v) {
      char hex[8];
      std::snprintf(hex, sizeof hex, "#%06x", v & 0xffffff);
      o[key] = hex;
    });
  }
  j["streams"] = json::array();
  for (const auto& c : s.streams) {
    json o;
    for (auto& k : kKinds)
      if (k.first == c.kind) o["kind"] = k.second;
    eachField(c, [&](const char* key, const auto& v) { o[key] = v; });
    j["streams"].push_back(std::move(o));
  }
  return j.dump(2, ' ', false, json::error_handler_t::replace);
}

bool storeFromJson(const std::string& text, Store& out) {
  json j = json::parse(text, nullptr, false);
  if (!j.is_object()) return false;
  out = Store{};
  if (auto it = j.find("settings"); it != j.end() && it->is_object()) {
    read(*it, "theme", out.settings.theme);
    oneOf(out.settings.theme, {"system", "kompas-dark", "dark", "kompas-light", "light", "own"});
    if (auto o = it->find("ownColors"); o != it->end() && o->is_object()) {
      out.settings.hasOwn = true;
      eachColor(out.settings.own, [&](const char* key, unsigned& v) {
        std::string hex;
        read(*o, key, hex);
        if (hex.size() == 7 && hex[0] == '#' && hex.find_first_not_of("0123456789abcdefABCDEF", 1) == std::string::npos)
          v = static_cast<unsigned>(std::stoul(hex.substr(1), nullptr, 16));
      });
    }
    read(*it, "motion", out.settings.motion);
    read(*it, "trayHintShown", out.settings.trayHintShown);
    if (auto h = it->find("recentHosts"); h != it->end() && h->is_array())
      for (auto& v : *h)
        if (v.is_string() && out.settings.recentHosts.size() < 8) out.settings.recentHosts.push_back(v);
  }
  if (auto it = j.find("streams"); it != j.end() && it->is_array())
    for (auto& o : *it) {
      if (!o.is_object()) continue;
      std::string kind;
      read(o, "kind", kind);
      for (auto& k : kKinds) {
        if (kind != k.second) continue;
        StreamConfig c = defaults(k.first);
        eachField(c, [&](const char* key, auto& v) { read(o, key, v); });
        clamp(c);
        // Someone may have copied a stream in the file
        const bool used = std::any_of(out.streams.begin(), out.streams.end(), [&](auto& other) { return other.id == c.id; });
        if (c.id.empty() || used) c.id = newId();
        out.streams.push_back(std::move(c));
      }
    }
  return true;
}

std::vector<StreamConfig> importQtCaster(const std::string& text) {
  std::vector<StreamConfig> out;
  json j = json::parse(text, nullptr, false);
  if (!j.is_object()) return out;
  for (auto& [key, o] : j.items()) {
    if (!o.is_object() || !o.contains("config") || !o["config"].is_object()) continue;
    const json& cfg = o["config"];
    std::string type, direction = "outgoing";
    read(o, "type", type);
    read(cfg, "direction", direction);
    if (type != "Video" && type != "Audio") continue;
    StreamConfig c = defaults(type == "Video"             ? Kind::SendScreen
                              : direction == "incoming" ? Kind::ReceiveSound
                                                        : Kind::SendSound);
    c.name = key;
    read(o, "name", c.name);
    c.autoStart = true;  // pinned meant: starts with the app
    read(cfg, "host", c.host);
    read(cfg, "port", c.port);
    if (c.kind == Kind::SendScreen) {
      read(cfg, "width", c.width);
      read(cfg, "height", c.height);
      read(cfg, "bitrate", c.videoKbps);
      std::string enc;
      read(cfg, "encoder", enc);
      c.encoder = enc == "x264enc"        ? "x264"
                  : enc == "vaapih264enc" ? "va"
                  : enc == "nvh264enc"    ? "nv"
                  : enc == "qsvh264enc"   ? "qsv"
                                          : "auto";
      read(cfg, "speedPreset", c.speedPreset);
      read(cfg, "tune", c.tune);
      read(cfg, "profile", c.profile);
      read(cfg, "qualityLevel", c.quality);
      read(cfg, "rateControl", c.rateControl);
    } else {
      if (c.kind == Kind::ReceiveSound && c.host == "0.0.0.0") c.host.clear();
      read(cfg, "codec", c.codec);
      read(cfg, "bitrate", c.audioKbps);
      read(cfg, "channels", c.channels);
      read(cfg, "sampleRate", c.sampleRate);
      read(cfg, "opusApplication", c.opusMode);
      read(cfg, "sinkDevice", c.device);
      read(cfg, "virtualSink", c.virtualDevice);
      read(cfg, "virtualSinkName", c.virtualName);
      // Qt-Caster also played a virtual microphone on the default speakers.
      c.alsoSpeakers = c.kind == Kind::ReceiveSound && c.virtualDevice;
      // Its latency and buffer times were shown as milliseconds but used as microseconds, so
      // the saved numbers never did what they say. They are left on automatic here.
      int buffer = 0;
      read(cfg, "bufferSize", buffer);
      if (buffer != 4096) c.socketBuffer = buffer;  // 4096 was the default, too small for bursts
    }
    clamp(c);
    out.push_back(std::move(c));
  }
  return out;
}

std::string configDir() {
  if (const char* e = g_getenv("KK_CASTER_CONFIG_DIR"); e && *e) return e;
  return join(g_get_user_config_dir(), "kk-caster");
}

Store loadStore(const std::string& dir, std::string& note) {
  Store s;
  const std::string path = join(dir, "streams.json");
  if (g_file_test(path.c_str(), G_FILE_TEST_EXISTS)) {
    if (storeFromJson(readFile(path), s)) return s;
    // Never write over a file that a person may be able to repair.
    const std::string aside = join(dir, "streams.damaged.json");
    g_rename(path.c_str(), aside.c_str());
    note = "The settings file was damaged. It is kept as streams.damaged.json.";
    return s;
  }
  const std::string base = g_get_user_config_dir();
  for (const char* old : {"Qt-Caster/Qt-Caster/saved-streams.json", "Qt-Caster/saved-streams.json",
                          "qt-caster/saved-streams.json"}) {
    auto found = importQtCaster(readFile(join(base, old)));
    if (found.empty()) continue;
    s.streams = std::move(found);
    note = s.streams.size() == 1 ? "Your pinned stream from Qt-Caster is here too."
                                 : "Your " + std::to_string(s.streams.size()) + " pinned streams from Qt-Caster are here too.";
    const auto open = std::count_if(s.streams.begin(), s.streams.end(), [](const StreamConfig& c) {
      return c.kind == Kind::SendSound && c.device.empty() && !c.virtualDevice;
    });
    if (open) note += " " + std::to_string(open) + (open == 1 ? " has" : " have") + " no device chosen, see the card" + (open == 1 ? "." : "s.");
    s.imported = true;
    break;
  }
  return s;
}

bool saveStore(const std::string& dir, const Store& s) {
  g_mkdir_with_parents(dir.c_str(), 0700);
  const std::string text = storeToJson(s);
  // Writes a new file and swaps it in, so a crash can't leave half a file.
  return g_file_set_contents(join(dir, "streams.json").c_str(), text.data(), static_cast<gssize>(text.size()), nullptr);
}

}  // namespace kk

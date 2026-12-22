#include "core/check.h"

#include <glib.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <nlohmann/json.hpp>
#include <thread>

#include "core/stream.h"

namespace kk {

const char* const kCheckHelp =
    "  --test send|receive screen|sound [options]\n"
    "               one stream without a window; prints what it measured, exit code 0 when it works\n"
    "      --to ADDRESS     send: the other computer\n"
    "      --port N         5900 when left out\n"
    "      --seconds N      how long to measure, 10 when left out\n"
    "      --wait N         receive: how long the other side may take to begin, 30 when left out\n"
    "      --encoder NAME   send a screen: auto, x264, va, nv, qsv, amf, mf, vt\n"
    "      --size WxH, --fps N, --codec opus|aac\n"
    "      --real           the real screen, microphone and speakers instead of a made-up picture and tone\n"
    "      --report FILE    also writes the result there\n";

namespace {

struct Wish {
  StreamConfig c;
  double seconds = 10, wait = 30;
  std::string report;
};

bool read(const std::vector<std::string>& a, Wish& w) {
  if (a.size() < 2 || (a[0] != "send" && a[0] != "receive") || (a[1] != "screen" && a[1] != "sound")) return false;
  const bool send = a[0] == "send", screen = a[1] == "screen";
  w.c = defaults(send ? screen ? Kind::SendScreen : Kind::SendSound : screen ? Kind::ReceiveScreen : Kind::ReceiveSound);
  w.c.name = "KK Caster test";
  w.c.port = 5900;
  w.c.madeUp = true;
  for (size_t i = 2; i < a.size(); ++i) {
    if (a[i] == "--real") {
      w.c.madeUp = false;
      continue;
    }
    if (i + 1 >= a.size()) return false;
    const std::string& key = a[i];
    const std::string& v = a[++i];
    if (key == "--to") w.c.host = v;
    else if (key == "--port") w.c.port = std::atoi(v.c_str());
    else if (key == "--seconds") w.seconds = std::atof(v.c_str());
    else if (key == "--wait") w.wait = std::atof(v.c_str());
    else if (key == "--encoder") w.c.encoder = v;
    else if (key == "--fps") w.c.fps = std::atoi(v.c_str());
    else if (key == "--codec") w.c.codec = v;
    else if (key == "--report") w.report = v;
    else if (key != "--size" || std::sscanf(v.c_str(), "%dx%d", &w.c.width, &w.c.height) != 2) return false;
  }
  clamp(w.c);
  return w.seconds > 0;
}

}  // namespace

int runCheck(const std::vector<std::string>& args) {
  Wish w;
  if (!read(args, w)) return std::fputs(kCheckHelp, stderr), 2;
  if (const std::string p = problemWith(w.c); !p.empty()) return std::fprintf(stderr, "%s\n", p.c_str()), 2;

  Stream s(w.c);
  const bool video = isVideo(w.c.kind), send = isSend(w.c.kind);
  s.setMeter(!video);
  if (video) s.setView(View::Small);
  s.start();

  int seconds = 0, live = 0;
  double kbps = 0, fps = 0, slowest = 1e9, loudest = 0, beganAt = 0;
  bool lit = false, moves = false;
  std::vector<uint8_t> before;
  const double startedAt = nowSeconds();
  double next = 0;
  while (s.state() != State::Failed) {
    runPosted();
    s.tick();
    const double now = nowSeconds();
    if (!beganAt) {
      if (s.state() == State::Live) beganAt = now, next = now + 1.5;  // the first second is never a whole one
      else if (now - startedAt > w.wait) break;
    } else {
      loudest = std::max(loudest, s.stats().level);
      if (Frame f; s.takeFrame(f)) {
        lit |= std::any_of(f.bgra.begin(), f.bgra.end(), [i = 0](uint8_t v) mutable { return i++ % 4 != 3 && v > 60; });
        moves |= !before.empty() && before != f.bgra;
        before = std::move(f.bgra);
      }
      if (now >= next) {
        next += 1;
        ++seconds;
        live += s.state() == State::Live;
        kbps += s.stats().kbps, fps += s.stats().fps, slowest = std::min(slowest, s.stats().fps);
        if (seconds >= w.seconds) break;
      }
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }

  std::string problem = s.message();
  if (!beganAt && problem.empty()) problem = send ? "Nothing went out." : "Nothing came in.";
  else if (beganAt && live < std::ceil(seconds * 0.9)) problem = "It stopped now and then.";
  else if (beganAt && video && !lit) problem = "The picture is black.";
  else if (beganAt && video && w.c.madeUp && !moves) problem = "The picture stands still.";
  else if (beganAt && !video && w.c.madeUp && loudest < 0.1) problem = "It is silent.";
  const bool good = seconds > 0 && problem.empty();

  auto tenth = [](double v) { return std::round(v * 10) / 10; };
  nlohmann::ordered_json r{{"works", good}, {"test", args[0] + " " + args[1]}, {"port", w.c.port}, {"seconds", seconds}, {"live_seconds", live}};
  if (seconds) r["kbps"] = std::round(kbps / seconds);
  if (seconds && video) r["fps"] = tenth(fps / seconds), r["slowest_fps"] = tenth(slowest);
  if (!video) r["loudest"] = std::round(loudest * 100) / 100;
  if (!send) r["lost_packets"] = s.stats().lost;
  if (!s.encoderLabel().empty()) r["encoder"] = s.encoderLabel();
  if (!s.input().label.empty()) r["records"] = s.input().label;
  if (!problem.empty()) r["problem"] = problem;
  s.stop();
  waitForStops();
  const std::string text = r.dump(2, ' ', false, nlohmann::json::error_handler_t::replace) + "\n";
  std::fputs(text.c_str(), stdout);
  std::fflush(stdout);
  if (!w.report.empty() && !g_file_set_contents(w.report.c_str(), text.c_str(), -1, nullptr)) std::fputs("The report can't be written.\n", stderr);
  return good ? 0 : 1;
}

}  // namespace kk

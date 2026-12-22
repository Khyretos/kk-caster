// Sends and receives real streams over this computer's own network, with the same code as the app.
// Needs a sound server for the sound streams (PipeWire or PulseAudio); without one those are skipped.
#include <gst/gst.h>

#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <thread>

#include "core/log.h"
#include "core/stream.h"

using namespace kk;

static int failures = 0;

static void run(std::vector<Stream*> all, double seconds) {
  const double end = nowSeconds() + seconds;
  while (nowSeconds() < end) {
    runPosted();
    for (auto* s : all) s->tick();
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
}

static void check(bool ok, const char* what, const Stream& s) {
  std::printf("%-4s %s (state %d, %.0f kbps, %.0f fps, level %.2f, lost %lld) %s\n", ok ? "ok" : "FAIL", what, int(s.state()), s.stats().kbps,
              s.stats().fps, s.stats().level, (long long)s.stats().lost, s.message().c_str());
  failures += !ok;
}

static void screen(int port, const char* encoder, const char* profile, int w, int h, const char* tune = "zerolatency") {
  StreamConfig a = defaults(Kind::SendScreen), b = defaults(Kind::ReceiveScreen);
  a.name = "screen", a.host = "127.0.0.1", a.port = b.port = port, a.encoder = encoder, a.profile = profile, a.width = w, a.height = h;
  a.tune = tune, a.videoKbps = 4000, a.fps = 30;
  b.name = "viewer";
  Stream send(a), get(b);
  send.start();
  run({&send}, 2.5);  // the viewer comes later on purpose
  get.setView(View::Small);
  send.setView(View::Small);
  get.start();
  Frame fs, fg;
  bool s1 = false, s2 = false;
  for (int i = 0; i < 5; ++i) run({&send, &get}, 1), s1 |= send.takeFrame(fs), s2 |= get.takeFrame(fg);
  const std::string name = std::string("screen ") + encoder + " " + profile + " " + std::to_string(w) + " " + tune;
  check(send.state() == State::Live && s1 && fs.width == 480, (name + ": sender").c_str(), send);
  check(get.state() == State::Live && s2 && fg.width == 480 && get.stats().fps > 20, (name + ": viewer who joined late").c_str(), get);
  bool lit = false;
  for (size_t i = 0; i + 3 < fg.bgra.size(); i += 4) lit |= fg.bgra[i] > 200;
  check(lit, "  the picture isn't black", get);
}

// A tone on the made-up speaker, for as long as it exists
struct Tone {
  GstElement* pipe = gst_parse_launch("audiotestsrc is-live=true volume=0.5 ! pulsesink device=kktest", nullptr);
  Tone() { gst_element_set_state(pipe, GST_STATE_PLAYING); }
  ~Tone() { gst_element_set_state(pipe, GST_STATE_NULL), gst_object_unref(pipe); }
};

// With PipeWire 1.0 the made-up speaker sometimes goes silent for everyone, also for other programs.
// Then what a stream records says nothing about the stream.
static bool toneIsHeard() {
  return std::system("command -v parec >/dev/null || exit 0; test $(timeout 1 parec -d kktest.monitor | tr -d '\\0' | head -c 9 | wc -c) -gt 0") == 0;
}

static void sound(int port, const char* codec, int channels, int rate) {
  StreamConfig a = defaults(Kind::SendSound), b = defaults(Kind::ReceiveSound);
  a.codec = b.codec = codec, a.channels = b.channels = channels, a.sampleRate = b.sampleRate = rate;
  a.host = "127.0.0.1", a.port = b.port = port, a.name = "sender", b.name = "receiver";
  a.device = "kktest.monitor";
  b.virtualDevice = true, b.virtualName = "KK-Test-Mic-" + std::to_string(port);
  std::optional<Tone> tone;
  Stream send(a), get(b);
  for (int i = 0; i < 3; ++i) {
    tone.emplace();
    for (Stream* s : {&get, &send}) s->setMeter(true), s->start();
    run({&send, &get}, 4);
    if (send.stats().level > 0.3 || toneIsHeard()) break;
    std::printf("note: nobody hears the tone, once more\n");
    send.stop(), get.stop(), tone.reset();
  }
  const std::string name = std::string("sound ") + codec + " " + std::to_string(channels) + " channels " + std::to_string(rate);
  check(send.state() == State::Live && send.stats().level > 0.3, (name + ": sender").c_str(), send);
  check(get.state() == State::Live && get.stats().level > 0.3, (name + ": receiver").c_str(), get);
}

static void trouble() {
  StreamConfig b = defaults(Kind::ReceiveScreen);
  b.name = "first", b.port = 5630;
  Stream one(b);
  one.start();
  run({&one}, 3);
  check(one.state() == State::Waiting, "nothing comes in", one);
  b.name = "second";
  Stream two(b);
  two.start();
  run({&one, &two}, 0.5);
  check(two.state() == State::Retrying && two.message().find("5630") != std::string::npos, "port in use is said plainly", two);
  one.stop();
  run({&two}, 4);
  check(two.state() == State::Waiting, "and it goes on by itself once the port is free", two);
  StreamConfig c = defaults(Kind::SendSound);
  Stream three(c);
  three.start();
  check(three.state() == State::Failed, "no address", three);
}

// Every choice in the form for pictures has to be one the encoder knows, and a window that is shared
// can have any size.
static void settings() {
  const StreamConfig usual = [] {
    StreamConfig c = defaults(Kind::SendScreen);
    c.host = "127.0.0.1", c.port = 5681, c.encoder = "x264", c.width = c.height = 0;
    return c;
  }();
  auto works = [](const StreamConfig& c, const std::string& size, const std::string& what) {
    std::string text = plansFor(c, {}).front().description;
    if (const auto at = text.find("width=1280,height=720"); at != std::string::npos) text.replace(at, 21, size);
    GError* err = nullptr;
    GstElement* p = gst_parse_launch(text.c_str(), &err);
    bool good = p && !err;
    if (good) {
      GstElement* out = gst_bin_get_by_name(GST_BIN(p), "sink");
      g_object_set(out, "host", "127.0.0.1", nullptr);
      gst_object_unref(out);
      gst_element_set_state(p, GST_STATE_PLAYING);
      GstBus* bus = gst_element_get_bus(p);
      if (GstMessage* m = gst_bus_timed_pop_filtered(bus, GST_SECOND, GST_MESSAGE_ERROR)) {
        gst_message_parse_error(m, &err, nullptr);
        good = false;
        gst_message_unref(m);
      }
      gst_object_unref(bus);
      GstElement* encoder = gst_bin_get_by_name(GST_BIN(p), "venc");
      GstPad* pad = gst_element_get_static_pad(encoder, "src");
      GstCaps* caps = gst_pad_get_current_caps(pad);
      good &= caps != nullptr;  // something came out
      if (caps) gst_caps_unref(caps);
      gst_object_unref(pad), gst_object_unref(encoder);
      gst_element_set_state(p, GST_STATE_NULL);
    }
    if (p) gst_object_unref(p);
    std::printf("%-4s %s%s%s\n", good ? "ok" : "FAIL", what.c_str(), err ? ": " : "", err ? err->message : "");
    if (err) g_error_free(err);
    failures += !good;
  };
  for (const char* tune : {"zerolatency", "none", "film", "animation", "grain", "stillimage", "fastdecode"}) {
    StreamConfig c = usual;
    c.tune = tune;
    works(c, "width=320,height=180", std::string("tuned for ") + tune);
  }
  for (const char* rate : {"cbr", "vbr", "cqp"})
    for (const char* profile : {"high", "main", "baseline"}) {
      StreamConfig c = usual;
      c.rateControl = rate, c.profile = profile;
      works(c, "width=320,height=180", std::string(rate) + " " + profile);
    }
  for (const char* size : {"width=641,height=361", "width=640,height=361", "width=641,height=360"}) works(usual, size, size);
}

// The other computer's sound comes in as our own virtual microphone. A stream that follows the
// default must never send that back, also when the system makes it the default.
// Needs a sound session of its own, because it changes the default: tools that do that are called here.
static void echo() {
  for (const char* n : {"kk_real_a", "kk_real_b"})
    if (std::system(("pactl load-module module-null-sink media.class=Audio/Source/Virtual sink_name=" + std::string(n) + " >/dev/null").c_str())) return void(std::printf("skipped: no pactl\n"));
  auto shell = [](const std::string& what) { return std::system(what.c_str()) == 0; };
  auto pactl = [&](const std::string& what) { return shell("pactl " + what + " >/dev/null"); };
  StreamConfig in = defaults(Kind::ReceiveSound), out = defaults(Kind::SendSound);
  in.name = "from-other", in.port = 5641, in.virtualDevice = true, in.virtualName = "KK-Own-Mic";
  out.name = "to-other", out.host = "127.0.0.1", out.port = 5642;
  pactl("set-default-source kk_real_a");
  Stream get(in), send(out);
  get.start(), send.start();
  run({&get, &send}, 3);
  check(send.state() == State::Live && send.sound().id == "kk_real_a", ("follows the default: " + send.sound().id).c_str(), send);
  pactl("set-default-source kk_real_b");
  run({&get, &send}, 3);
  check(send.state() == State::Live && send.sound().id == "kk_real_b", ("and moves along: " + send.sound().id).c_str(), send);
  pactl("set-default-source KK-Own-Mic");
  run({&get, &send}, 3);
  check(send.state() == State::Live && send.sound().id.rfind("kk_real_", 0) == 0, ("our own became the default: " + send.sound().id).c_str(), send);
  send.stop(), send.start();
  run({&get, &send}, 3);
  check(send.state() == State::Live && send.sound().id.rfind("kk_real_", 0) == 0, ("our own is the default at the start: " + send.sound().id).c_str(), send);
  out.device = "kk_gone";
  send.setConfig(out);
  run({&get, &send}, 3);
  check(send.state() == State::Live && send.sound().missing && send.sound().id.rfind("kk_real_", 0) == 0, "a chosen device that isn't there", send);
  out.device = "KK-Own-Mic";
  send.setConfig(out);
  run({&get, &send}, 3);
  check(send.running() && send.sound().id == "KK-Own-Mic", "our own can still be chosen", send);
  out.device.clear();
  send.setConfig(out);
  run({&get, &send}, 2);
  shell("for m in $(pactl list short modules | grep -e sink_name=kk_real_ | cut -f1); do pactl unload-module $m; done");
  run({&get, &send}, 4);
  check(send.state() == State::Retrying && send.message().find("own") != std::string::npos, "no other microphone left", send);
}

// A microphone that PipeWire's echo canceller cleaned, as people set up in their sound settings.
// It is virtual, but not ours, so it is recorded like any other. Changes the default too.
static void cleaned() {
  auto pactl = [](const std::string& what) { return std::system(("pactl " + what + " >/dev/null").c_str()) == 0; };
  auto clean = [](const std::string& name) {  // gives the number to take it away with
    std::string number;
    if (FILE* p = popen(("pactl load-module module-echo-cancel aec_method=null source_name=" + name + " sink_name=" + name +
                         "_speakers source_master=kktest.monitor sink_master=kk_elsewhere").c_str(), "r")) {
      char text[32] = "";
      if (std::fgets(text, sizeof text, p)) number = text;
      pclose(p);
    }
    return number;
  };
  if (!pactl("load-module module-null-sink sink_name=kk_elsewhere")) return void(std::printf("skipped: no pactl\n"));
  const std::string first = clean("kk_clean");
  if (first.empty() || clean("kk_clean_too").empty()) return void(std::printf("skipped: no echo canceller\n"));
  pactl("load-module module-null-sink media.class=Audio/Source/Virtual sink_name=kk_plain");
  const Tone tone;
  StreamConfig in = defaults(Kind::ReceiveSound), a = defaults(Kind::SendSound), b;
  in.name = "from-other", in.port = 5661, in.virtualDevice = true, in.virtualName = "KK-Own-Mic";
  a.name = "follows", a.host = "127.0.0.1", a.port = 5662;
  b = a, b.name = "chosen", b.port = 5663, b.device = "kk_clean";
  Stream get(in), follows(a), chosen(b);
  auto wait = [&](double seconds) { run({&get, &follows, &chosen}, seconds); };
  auto records = [&](Stream& s, const char* what, const std::string& device, bool sound = true) {
    const bool heard = s.stats().level > 0.3;
    const bool silentForAll = sound && !heard && !toneIsHeard();
    if (silentForAll) std::printf("note: nobody hears the tone now\n");
    check(s.state() == State::Live && s.sound().id == device && (heard == sound || silentForAll), (what + (": " + s.sound().id)).c_str(), s);
  };
  pactl("set-default-source kk_clean");
  for (Stream* s : {&get, &follows, &chosen}) s->setMeter(true), s->start();
  wait(4);
  records(follows, "a cleaned microphone is the default", "kk_clean");
  records(chosen, "a cleaned microphone is chosen", "kk_clean");
  pactl("set-default-source kk_clean_too");
  wait(4);
  records(follows, "the default changed to another one", "kk_clean_too");
  records(chosen, "the chosen one stays", "kk_clean");
  pactl("set-default-source kk_plain");
  wait(4);
  records(follows, "the default changed to a silent one", "kk_plain", false);
  pactl("set-default-source KK-Own-Mic");
  pactl("unload-module " + first.substr(0, first.find('\n')));
  wait(5);
  check(chosen.state() == State::Live && chosen.sound().missing && chosen.sound().id.rfind("kk_", 0) == 0,
        ("the chosen one went away: " + chosen.sound().id).c_str(), chosen);
  check(follows.state() == State::Live && follows.sound().id.rfind("kk_", 0) == 0, ("our own became the default: " + follows.sound().id).c_str(), follows);
  clean("kk_clean");
  pactl("set-default-source kk_clean");
  wait(5);
  records(chosen, "the chosen one came back", "kk_clean");
  records(follows, "it is the default again", "kk_clean");
}

// How loud it is on a source, for a moment
static double loudness(const std::string& source) {
  GstElement* p = gst_parse_launch(("pulsesrc device=" + source + " ! audioconvert ! level interval=100000000 ! fakesink").c_str(), nullptr);
  gst_element_set_state(p, GST_STATE_PLAYING);
  GstBus* bus = gst_element_get_bus(p);
  double loudest = -200;
  for (int i = 0; i < 12; ++i)
    if (GstMessage* m = gst_bus_timed_pop_filtered(bus, 2 * GST_SECOND, GST_MESSAGE_ELEMENT)) {
      G_GNUC_BEGIN_IGNORE_DEPRECATIONS
      const auto* a = static_cast<GValueArray*>(g_value_get_boxed(gst_structure_get_value(gst_message_get_structure(m), "peak")));
      loudest = std::max(loudest, g_value_get_double(g_value_array_get_nth(const_cast<GValueArray*>(a), 0)));
      G_GNUC_END_IGNORE_DEPRECATIONS
      gst_message_unref(m);
    }
  gst_object_unref(bus);
  gst_element_set_state(p, GST_STATE_NULL);
  gst_object_unref(p);
  return loudest;
}

// Names that are the same, and settings that together send the sound in a circle.
static void loops() {
  auto pactl = [](const std::string& what) { return std::system(("pactl " + what + " >/dev/null").c_str()) == 0; };
  if (!pactl("load-module module-null-sink media.class=Audio/Source/Virtual sink_name=kk_quiet")) return void(std::printf("skipped: no pactl\n"));
  auto quiet = [](const std::string& source, const char* what, const Stream& s, bool wanted) {
    const double db = loudness(source);
    check((db < -90) == wanted, (std::string(what) + ": " + std::to_string(db) + " dB").c_str(), s);
  };
  pactl("unload-module module-null-sink");  // also what is left of other tests
  pactl("load-module module-null-sink media.class=Audio/Source/Virtual sink_name=kk_quiet");
  // The other computer
  StreamConfig far = defaults(Kind::SendSound);
  far.name = "far", far.host = "127.0.0.1", far.port = 5671, far.madeUp = true;
  Stream other(far);

  // A microphone named like its own stream, heard on the speakers too. And a stream that sends has that name as well.
  StreamConfig in = defaults(Kind::ReceiveSound), out = defaults(Kind::SendSound);
  in.name = "Mic", in.port = 5671, in.virtualDevice = in.alsoSpeakers = true;
  out.name = "My Mic", out.host = "127.0.0.1", out.port = 5672, out.device = "kk_quiet";
  StreamConfig named = out;
  named.name = "Mic", named.port = 5673;
  Stream get(in), send(out), same(named);
  std::vector<Stream*> all{&other, &get, &send, &same};
  for (Stream* s : all) s->setMeter(true), s->start();
  run(all, 3);
  check(get.state() == State::Live && get.stats().level > 0.3, "a microphone works without any speakers", get);
  pactl("load-module module-null-sink sink_name=kktest"), pactl("set-default-sink kktest");
  run(all, 4);
  check(get.state() == State::Live && get.stats().level > 0.3, "it comes in", get);
  quiet("Mic", "programs can record it", get, false);
  check(same.state() == State::Live && same.stats().level < 0.05, "it isn't sent back by a stream with the same name", same);
  other.stop();
  run(all, 2);
  quiet("Mic", "and it is silent when the other side stops", get, true);
  same.stop(), get.stop(), send.stop();

  // Our own virtual speaker becomes the default: what comes in must not be sent on
  other.start();
  out.device.clear(), out.virtualDevice = true, out.virtualName = "KK-Out";
  in.virtualDevice = false;
  send.setConfig(out), get.setConfig(in);
  send.start();
  run(all, 1);
  pactl("set-default-sink KK-Out");
  get.start();
  run(all, 4);
  check(get.state() == State::Live && get.sound().id == "kktest", ("our own speaker is the default: " + get.sound().id).c_str(), get);
  check(send.state() == State::Live && send.stats().level < 0.05, "so nothing goes back", send);
  pactl("set-default-sink kktest");
  run(all, 3);
  check(get.state() == State::Live && get.sound().id.empty(), "it follows the default again", get);

  // The chosen speakers aren't there, like a headset that is off
  in.device = "kk_headset", in.virtualDevice = in.alsoSpeakers = true;
  get.setConfig(in);
  run(all, 4);
  check(get.state() == State::Live && get.sound().missing, "the chosen speakers aren't there", get);
  pactl("load-module module-null-sink sink_name=kk_headset");
  run(all, 4);
  check(get.state() == State::Live && get.sound().id == "kk_headset" && !get.sound().missing, "and there they are", get);
  quiet("kk_headset.monitor", "it plays there", get, false);

  // No speakers at all, only our own
  in.device.clear();
  get.setConfig(in);
  pactl("unload-module module-null-sink");
  run(all, 4);
  check(get.state() == State::Live, "without speakers the microphone goes on", get);
  quiet("Mic", "and has sound", get, false);
  quiet("KK-Out.monitor", "still nothing goes back", send, true);
  in.virtualDevice = false;
  get.setConfig(in);
  run(all, 2);
  check(get.state() == State::Retrying && get.message().find("own") != std::string::npos, "only our own speaker is left", get);
  pactl("load-module module-null-sink sink_name=kktest");
  run(all, 8);
  check(get.state() == State::Live && get.sound().id.find("KK") == std::string::npos, "it plays again once there is one", get);
}

// The sound system goes away and comes back, for example after an update. Only in tests/session.sh.
static void restart() {
  StreamConfig in = defaults(Kind::ReceiveSound), out = defaults(Kind::SendSound);
  in.name = "receiver", in.port = out.port = 5651, in.virtualDevice = true, in.virtualName = "KK-Back-Again";
  out.name = "sender", out.host = "127.0.0.1", out.virtualDevice = true, out.virtualName = "KK-Speaker";
  Stream get(in), send(out);
  get.start(), send.start();
  run({&get, &send}, 3);
  check(send.state() == State::Live && get.state() == State::Live, "both work", get);
  auto listed = [](const char* name) {
    for (auto& d : listAudioDevices(true))
      if (d.id == name) return true;
    return false;
  };
  check(listed("KK-Back-Again") && listed("KK-Speaker.monitor"), "other programs can see the devices", get);
  check(!std::system("kill $(cat $XDG_RUNTIME_DIR/pipewire.pid)"), "PipeWire ends", send);
  run({&get, &send}, 12);
  check(send.state() == State::Live && get.state() == State::Live && listed("KK-Back-Again"), "both came back, with their devices", get);
  std::string error;
  auto twice = makeVirtualDevice({"KK-Back-Again", true, 2, false}, error);
  check(!twice && error.find("already") != std::string::npos, "a name can be used once", get);
}

int main(int argc, char** argv) {
  g_setenv("KK_CASTER_TEST_SCREEN", "1", TRUE);
  gst_init(&argc, &argv);
  // One group per run, so that they can run side by side.
  const std::string group = argc > 1 ? argv[1] : "trouble";
  // These change the default microphone and speaker, or restart the sound system. Not on someone's own desktop.
  for (const char* own : {"echo", "cleaned", "loops", "restart"})
    if (group == own && g_strcmp0(g_getenv("KK_TEST_SESSION"), "inside"))
      return std::printf("This changes the sound settings, so it only runs in a session of its own: tests/session.sh %s %s\n", argv[0], own), 2;
  if (group == "trouble") trouble();
  if (group == "settings") settings();
  if (group == "screen-high") screen(5610, "x264", "high", 1280, 720);
  if (group == "screen-baseline") screen(5611, "x264", "baseline", 640, 360, "none");
  if (group == "screen-auto") screen(5612, "auto", "main", 0, 0);
  if (group == "opus") sound(5620, "opus", 2, 48000), sound(5620, "opus", 1, 48000);
  if (group == "opus-surround") sound(5621, "opus", 6, 48000), sound(5621, "opus", 8, 48000);
  if (group == "aac") sound(5622, "aac", 2, 48000), sound(5622, "aac", 2, 44100), sound(5622, "aac", 6, 48000);
  if (group == "echo") echo();
  if (group == "cleaned") cleaned();
  if (group == "loops") loops();
  if (group == "restart") restart();
  waitForStops();
  std::printf(failures ? "%d failed\n" : "all passed\n", failures);
  return failures != 0;
}

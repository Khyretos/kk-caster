#include "core/stream.h"

#include <gst/app/gstappsink.h>
#include <gst/video/video.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <future>
#include <utility>

#include "core/log.h"

namespace kk {
namespace {

std::mutex gStopMutex;
std::vector<std::future<void>> gStops;

struct Unref {
  void operator()(GstElement* e) const { gst_object_unref(e); }
};
using Element = std::unique_ptr<GstElement, Unref>;

Element child(GstElement* pipe, const char* name) { return Element(gst_bin_get_by_name(GST_BIN(pipe), name)); }

bool hasProperty(GstElement* e, const char* p) { return g_object_class_find_property(G_OBJECT_GET_CLASS(e), p) != nullptr; }

void setText(GstElement* e, const char* p, const std::string& v) {
  if (e && hasProperty(e, p)) g_object_set(e, p, v.c_str(), nullptr);
}

// The names other programs and saved mixer settings know a sound stream by.
// `onlyThis`: when the device goes away, stop instead of moving to whatever is the default then.
// Not with node.dont-fallback: WirePlumber 0.5 then refuses devices it can't link at once, such as
// the cleaned microphone of PipeWire's echo canceller.
void nameSound(GstElement* e, const std::string& name, bool onlyThis = false, const std::string& mark = {}) {
  if (!e) return;
  setText(e, "client-name", name);
  if (hasProperty(e, "stream-properties")) {
    GstStructure* s = gst_structure_new("props", "media.name", G_TYPE_STRING, name.c_str(), nullptr);
    if (onlyThis) gst_structure_set(s, "node.dont-reconnect", G_TYPE_STRING, "true", nullptr);
    if (!mark.empty()) gst_structure_set(s, "object.path", G_TYPE_STRING, mark.c_str(), nullptr);
    g_object_set(e, "stream-properties", s, nullptr);
    gst_structure_free(s);
  }
}

std::string explain(const GError* err, const char* debug, const StreamConfig& c) {
  const std::string text = std::string(err->message) + " " + (debug ? debug : "");
  auto has = [&](const char* s) { return text.find(s) != std::string::npos; };
  if (has("already in use") || (has("Error binding to address") && c.host.empty()))  // Windows doesn't give a reason
    return "Port " + std::to_string(c.port) + " is already used by another program.";
  if (has("Error binding to address") || has("Cannot assign requested address")) return "This computer doesn't have the address " + c.host + ".";
  if (has("not resolve") || has("resolving") || has("Name or service not known") || has("Unknown host"))
    return "Can't find a computer called " + c.host + ".";
  if (has("Network is unreachable") || has("No route to host")) return "Can't reach " + c.host + " over the network.";
  if (has("Connection refused") && !isVideo(c.kind)) return "The sound system of this computer doesn't answer.";
  if (err->domain == GST_RESOURCE_ERROR && err->code == GST_RESOURCE_ERROR_NOT_FOUND) return "The chosen device isn't there.";
  if (err->domain == GST_CORE_ERROR && err->code == GST_CORE_ERROR_MISSING_PLUGIN) return "A part of GStreamer is missing on this computer.";
  return err->message;
}

}  // namespace

double nowSeconds() { return static_cast<double>(g_get_monotonic_time()) / 1e6; }

void waitForStops() {
  std::vector<std::future<void>> all;
  {
    std::lock_guard lock(gStopMutex);
    all.swap(gStops);
  }
  for (auto& f : all) f.wait();
}

struct Stream::Tap {
  std::atomic<uint64_t> bytes{0}, frames{0};
  std::atomic<bool> needKey{false};
  std::atomic<gint64> showEvery{0};  // microseconds
  gint64 lastShown = 0;
  std::mutex mutex;
  Frame frame;
  bool fresh = false;
  int fps = 60;
  // The last picture that was sent
  std::mutex lastMutex;
  GstBuffer* last = nullptr;
  std::atomic<gint64> firstAt{0}, lastAt{0};

  static GstPadProbeReturn count(GstPad*, GstPadProbeInfo* info, gpointer p) {
    auto* t = static_cast<Tap*>(p);
    if (GstBuffer* b = GST_PAD_PROBE_INFO_BUFFER(info); b && (info->type & GST_PAD_PROBE_TYPE_BUFFER))
      t->bytes += gst_buffer_get_size(b);
    else if (info->type & GST_PAD_PROBE_TYPE_BUFFER_LIST)
      t->bytes += gst_buffer_list_calculate_size(GST_PAD_PROBE_INFO_BUFFER_LIST(info));
    return GST_PAD_PROBE_OK;
  }
  static GstPadProbeReturn countFrames(GstPad*, GstPadProbeInfo*, gpointer p) {
    ++static_cast<Tap*>(p)->frames;
    return GST_PAD_PROBE_OK;
  }
  // A decoder that starts in the middle shows garbage until the next key frame.
  static GstPadProbeReturn waitForKey(GstPad*, GstPadProbeInfo* info, gpointer p) {
    auto* t = static_cast<Tap*>(p);
    if (!t->needKey) return GST_PAD_PROBE_OK;
    if (GST_BUFFER_FLAG_IS_SET(GST_PAD_PROBE_INFO_BUFFER(info), GST_BUFFER_FLAG_DELTA_UNIT)) return GST_PAD_PROBE_DROP;
    t->needKey = false;
    return GST_PAD_PROBE_OK;
  }
  // Fewer pictures for the small view. A videorate element would slow down the stream itself too:
  // its limit travels up through the tee.
  static GstPadProbeReturn thin(GstPad*, GstPadProbeInfo*, gpointer p) {
    auto* t = static_cast<Tap*>(p);
    const gint64 now = g_get_monotonic_time();
    if (now - t->lastShown < t->showEvery) return GST_PAD_PROBE_DROP;
    t->lastShown = now;
    return GST_PAD_PROBE_OK;
  }
  // The time a picture arrives, as repeated ones also get (see repeatPicture); the times of a screen
  // capture itself can't be mixed with those.
  static GstPadProbeReturn stampNow(GstPad* pad, GstPadProbeInfo* info, gpointer) {
    GstElement* src = gst_pad_get_parent_element(pad);
    if (!src) return GST_PAD_PROBE_OK;
    if (GstClock* clock = gst_element_get_clock(src)) {
      const GstClockTime now = gst_clock_get_time(clock), base = gst_element_get_base_time(src);
      GstBuffer* b = gst_buffer_make_writable(GST_PAD_PROBE_INFO_BUFFER(info));
      GST_BUFFER_PTS(b) = now > base ? now - base : 0;
      GST_BUFFER_DTS(b) = GST_CLOCK_TIME_NONE;
      GST_PAD_PROBE_INFO_DATA(info) = b;
      gst_object_unref(clock);
    }
    gst_object_unref(src);
    return GST_PAD_PROBE_OK;
  }
  static GstPadProbeReturn keep(GstPad*, GstPadProbeInfo* info, gpointer p) {
    auto* t = static_cast<Tap*>(p);
    GstBuffer* b = GST_PAD_PROBE_INFO_BUFFER(info);
    std::lock_guard lock(t->lastMutex);
    gst_buffer_replace(&t->last, b);
    t->lastAt = g_get_monotonic_time();
    if (!t->firstAt) t->firstAt = t->lastAt.load();
    return GST_PAD_PROBE_OK;
  }
  ~Tap() { gst_buffer_replace(&last, nullptr); }
  // Opening, closing or resizing the view asks everything above it to agree on a format again. The
  // stream itself must not notice: the screen capture would throw away pictures still in use.
  static GstPadProbeReturn keepFormat(GstPad*, GstPadProbeInfo* info, gpointer) {
    return GST_EVENT_TYPE(GST_PAD_PROBE_INFO_EVENT(info)) == GST_EVENT_RECONFIGURE ? GST_PAD_PROBE_DROP : GST_PAD_PROBE_OK;
  }
  // A screen has no fixed frame rate, and some encoders then divide the bitrate as if it were 30.
  static GstPadProbeReturn nameRate(GstPad*, GstPadProbeInfo* info, gpointer p) {
    GstEvent* e = GST_PAD_PROBE_INFO_EVENT(info);
    if (GST_EVENT_TYPE(e) != GST_EVENT_CAPS) return GST_PAD_PROBE_OK;
    GstCaps* caps = nullptr;
    gst_event_parse_caps(e, &caps);
    int n = 0, d = 1;
    if (gst_structure_get_fraction(gst_caps_get_structure(caps, 0), "framerate", &n, &d) && n > 0) return GST_PAD_PROBE_OK;
    GstCaps* fixed = gst_caps_copy(caps);
    gst_caps_set_simple(fixed, "framerate", GST_TYPE_FRACTION, static_cast<Tap*>(p)->fps, 1, nullptr);
    GST_PAD_PROBE_INFO_DATA(info) = gst_event_new_caps(fixed);
    gst_caps_unref(fixed);
    gst_event_unref(e);
    return GST_PAD_PROBE_OK;
  }
  static GstFlowReturn onSample(GstAppSink* sink, gpointer p) {
    auto* t = static_cast<Tap*>(p);
    GstSample* s = gst_app_sink_pull_sample(sink);
    if (!s) return GST_FLOW_EOS;
    GstVideoInfo info;
    GstVideoFrame f;
    if (GstCaps* caps = gst_sample_get_caps(s); caps && gst_video_info_from_caps(&info, caps) &&
                                                gst_video_frame_map(&f, &info, gst_sample_get_buffer(s), GST_MAP_READ)) {
      const int w = GST_VIDEO_FRAME_WIDTH(&f), h = GST_VIDEO_FRAME_HEIGHT(&f), stride = GST_VIDEO_FRAME_PLANE_STRIDE(&f, 0);
      const auto* from = static_cast<const uint8_t*>(GST_VIDEO_FRAME_PLANE_DATA(&f, 0));
      {
        std::lock_guard lock(t->mutex);
        t->frame.width = w, t->frame.height = h;
        t->frame.bgra.resize(static_cast<size_t>(w) * h * 4);
        for (int y = 0; y < h; ++y) std::memcpy(&t->frame.bgra[static_cast<size_t>(y) * w * 4], from + static_cast<ptrdiff_t>(y) * stride, w * 4);
        t->fresh = true;
      }
      gst_video_frame_unmap(&f);
      wake();
    }
    gst_sample_unref(s);
    return GST_FLOW_OK;
  }
  static GstCaps* payloadCaps(GstElement*, guint pt, gpointer p) {
    return gst_caps_from_string(incomingCaps(*static_cast<const StreamConfig*>(p), static_cast<int>(pt)).c_str());
  }
};

Stream::Stream(StreamConfig c) : cfg_(std::move(c)) { clamp(cfg_); }
Stream::~Stream() { stop(); }

void Stream::set(State s, std::string message) {
  if (s != state_) logf("%s: %s%s%s", cfg_.name.c_str(),
                        std::array{"stopped", "asking for the screen", "starting", "live", "waiting for data", "will retry", "failed"}[static_cast<int>(s)],
                        message.empty() ? "" : ", ", message.c_str());
  state_ = s;
  message_ = std::move(message);
}

void Stream::setConfig(StreamConfig c) {
  clamp(c);
  // Another size or address doesn't need a new permission for the same screen.
  const bool wasRunning = running();
  auto grant = wasRunning && c.kind == cfg_.kind && c.showCursor == cfg_.showCursor && c.screenIndex == cfg_.screenIndex
                   ? std::move(grant_) : nullptr;
  stop();
  cfg_ = std::move(c);
  if (!wasRunning) return;
  if (grant) {
    grant_ = std::move(grant);
    retries_ = 0;
    launch();
  } else {
    start();
  }
}

void Stream::start() {
  if (running()) return;
  retries_ = 0;
  encoder_.clear();
  if (std::string p = problemWith(cfg_); !p.empty()) return set(State::Failed, p);
  if (cfg_.kind != Kind::SendScreen) return launch();

  set(State::Asking);
  request_ = askForScreen(
      cfg_,
      [this](ScreenAnswer a) {
        if (state_ != State::Asking) return;
        // This function belongs to request_, so request_ has to outlive it.
        post([r = std::shared_ptr<ScreenRequest>(std::move(request_))] {});
        if (!a.grant) return a.error.empty() ? set(State::Stopped, "No screen was chosen.") : set(State::Failed, a.error);
        grant_ = std::move(a.grant);
        if (a.restoreToken != cfg_.restoreToken) cfg_.restoreToken = a.restoreToken, dirty_ = true;
        launch();
      },
      [this] {
        if (!running()) return;
        stop();
        set(State::Stopped, "You stopped sharing from the desktop.");
      });
}

void Stream::launch() {
  plans_.clear();
  plan_ = 0;
  everLive_ = false;
  std::string error;
  if (device_ && !device_->working()) device_.reset();  // the sound system was restarted
  // Without speakers a microphone still works
  const bool heard = cfg_.kind == Kind::ReceiveSound && cfg_.virtualDevice && cfg_.alsoSpeakers && pickOutput(cfg_.device).problem.empty();
  if (heard != std::exchange(heard_, heard)) device_.reset();
  if (cfg_.virtualDevice && !isVideo(cfg_.kind) && !device_) {
    device_ = makeVirtualDevice({deviceName(cfg_), cfg_.kind == Kind::ReceiveSound, cfg_.channels, heard_}, error);
    if (!device_) return broke(error, true);
  }
  for (;;) {
    if (tryLaunch(error)) return;
    teardown();
    if (++plan_ >= plans_.size()) return broke(error, true);
    logf("%s: %s, trying another way", cfg_.name.c_str(), error.c_str());
  }
}

bool Stream::tryLaunch(std::string& error) {
  ScreenSource src;
  if (cfg_.kind == Kind::SendScreen) {
    if (!grant_) return error = "The screen can't be recorded.", false;
    src = grant_->open(error);
    if (!error.empty()) return false;
  }
  if (plans_.empty()) plans_ = plansFor(cfg_, src);
  if (plans_.empty()) return error = "No video encoder was found on this computer.", false;
  if (cfg_.kind == Kind::SendSound && !cfg_.madeUp) {
    sound_ = device_ ? SoundPick{device_->streamDevice(), "", false, ""} : pickInput(cfg_.device);
    if (!sound_.problem.empty()) return error = sound_.problem, false;
  }
  if (cfg_.kind == Kind::ReceiveSound && !cfg_.madeUp) {
    const std::string own = device_ ? device_->streamDevice() : "";
    sound_ = own.empty() ? pickOutput(cfg_.device) : SoundPick{own, "", false, ""};
    if (!sound_.problem.empty()) return error = sound_.problem, false;
  }
  const Plan plan = plansFor(cfg_, src)[std::min(plan_, plans_.size() - 1)];  // again, for the new connection number

  GError* err = nullptr;
  pipe_ = gst_parse_launch(plan.description.c_str(), &err);
  if (!pipe_ || err) {
    error = err ? explain(err, nullptr, cfg_) : "The stream can't be made.";
    if (err) g_error_free(err);
    return false;
  }
  set(State::Starting);
  encoder_ = plan.encoderLabel;
  tap_ = std::make_shared<Tap>();
  tap_->fps = cfg_.fps;
  bytesSeen_ = framesSeen_ = framesAtKey_ = 0;
  launchedAt_ = lastSecond_ = lastKey_ = nowSeconds();

  // Text from people is never put in the description itself.
  Element in = child(pipe_, "src"), out = child(pipe_, "sink");
  if (isSend(cfg_.kind)) {
    setText(out.get(), "host", cfg_.host);
    if (!isVideo(cfg_.kind)) {
      nameSound(in.get(), cfg_.name, !sound_.id.empty());
      if (!sound_.id.empty()) setText(in.get(), "device", sound_.id);
    }
  } else {
    if (!cfg_.host.empty()) setText(in.get(), "address", cfg_.host);
    GstCaps* caps = gst_caps_from_string(incomingCaps(cfg_, -1).c_str());
    g_object_set(in.get(), "caps", caps, nullptr);
    gst_caps_unref(caps);
    // Senders number their payload differently (96, 97, ...), so take whichever comes.
    g_signal_connect_data(child(pipe_, "jitter").get(), "request-pt-map", G_CALLBACK(Tap::payloadCaps), new StreamConfig(cfg_),
                          [](gpointer p, GClosure*) { delete static_cast<StreamConfig*>(p); }, GConnectFlags(0));
    if (cfg_.kind == Kind::ReceiveSound) {
      nameSound(out.get(), cfg_.name, false, heard_ && device_ ? device_->streamMark() : "");
      if (!sound_.id.empty()) setText(out.get(), "device", sound_.id);
    }
  }

  auto add = [&](const char* element, const char* pad, GstPadProbeType type, GstPadProbeCallback cb) {
    if (Element e = child(pipe_, element)) {
      GstPad* p = gst_element_get_static_pad(e.get(), pad);
      gst_pad_add_probe(p, type, cb, tap_.get(), nullptr);
      gst_object_unref(p);
    }
  };
  add(isSend(cfg_.kind) ? "pay" : "src", "src", GstPadProbeType(GST_PAD_PROBE_TYPE_BUFFER | GST_PAD_PROBE_TYPE_BUFFER_LIST), Tap::count);
  if (cfg_.kind == Kind::SendScreen) {
    if (Element capture = child(pipe_, "src")) {
      GstElementFactory* f = gst_element_get_factory(capture.get());
      if (f && g_str_equal(GST_OBJECT_NAME(f), "pipewiresrc")) add("src", "src", GST_PAD_PROBE_TYPE_BUFFER, Tap::stampNow);
    }
    add("t", "sink", GST_PAD_PROBE_TYPE_BUFFER, Tap::keep);
    add("venc", "src", GST_PAD_PROBE_TYPE_BUFFER, Tap::countFrames);
    add("venc", "sink", GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM, Tap::nameRate);
  }
  if (cfg_.kind == Kind::ReceiveScreen) add("pvalve", "sink", GST_PAD_PROBE_TYPE_BUFFER, Tap::countFrames);
  add("pvalve", "src", GST_PAD_PROBE_TYPE_BUFFER, Tap::waitForKey);
  add("pvalve", "sink", GST_PAD_PROBE_TYPE_EVENT_UPSTREAM, Tap::keepFormat);
  add("pgate", "src", GST_PAD_PROBE_TYPE_BUFFER, Tap::thin);
  if (Element ps = child(pipe_, "psink")) {
    GstAppSinkCallbacks cb{};
    cb.new_sample = Tap::onSample;
    gst_app_sink_set_callbacks(GST_APP_SINK(ps.get()), &cb, tap_.get(), nullptr);
  }

  GstBus* bus = gst_element_get_bus(pipe_);
  gst_bus_set_sync_handler(bus, [](GstBus*, GstMessage* m, gpointer) {
    const auto t = GST_MESSAGE_TYPE(m);
    if (t == GST_MESSAGE_ERROR || t == GST_MESSAGE_EOS || t == GST_MESSAGE_ELEMENT) {
      wake();
      return GST_BUS_PASS;
    }
    if (t == GST_MESSAGE_LATENCY || t == GST_MESSAGE_WARNING) return GST_BUS_PASS;
    gst_message_unref(m);
    return GST_BUS_DROP;
  }, nullptr, nullptr);
  gst_object_unref(bus);

  applyView();
  setMeter(meter_);
  if (gst_element_set_state(pipe_, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
    error = "The stream can't start.";
    bus = gst_element_get_bus(pipe_);
    if (GstMessage* m = gst_bus_pop_filtered(bus, GST_MESSAGE_ERROR)) {
      gchar* debug = nullptr;
      gst_message_parse_error(m, &err, &debug);
      error = explain(err, debug, cfg_);
      logf("%s: %s (%s)", cfg_.name.c_str(), err->message, debug ? debug : "");
      g_error_free(err);
      g_free(debug);
      gst_message_unref(m);
    }
    gst_object_unref(bus);
    return false;
  }
  return true;
}

void Stream::teardown() {
  if (!pipe_) return;
  std::lock_guard lock(gStopMutex);
  gStops.erase(std::remove_if(gStops.begin(), gStops.end(),
                              [](auto& f) { return f.wait_for(std::chrono::seconds(0)) == std::future_status::ready; }),
               gStops.end());
  // The tap has to live until the last GStreamer thread is done with it.
  gStops.push_back(std::async(std::launch::async, [p = std::exchange(pipe_, nullptr), t = std::move(tap_)] {
    gst_element_set_state(p, GST_STATE_NULL);
    gst_object_unref(p);
  }));
}

void Stream::stop() {
  request_.reset();
  const bool heldPort = pipe_ && !isSend(cfg_.kind);
  teardown();
  // A new stream may want the same port or device right away.
  if (heldPort || device_) waitForStops();
  device_.reset();
  grant_.reset();
  stats_ = {};
  if (state_ != State::Stopped) set(State::Stopped);
}

void Stream::broke(const std::string& forPeople, bool worthRetrying) {
  teardown();
  stats_.kbps = stats_.fps = stats_.level = 0;
  if (!worthRetrying) {
    device_.reset();
    grant_.reset();
    return set(State::Failed, forPeople);
  }
  static const double waits[] = {1, 2, 5, 10, 30};
  retryAt_ = nowSeconds() + waits[std::min(retries_++, 4)];
  set(State::Retrying, forPeople);
}

bool Stream::tick() {
  const double now = nowSeconds();
  if (state_ == State::Retrying && now >= retryAt_) {
    launch();
    return true;
  }
  if (!pipe_) return false;
  bool changed = false;

  GstBus* bus = gst_element_get_bus(pipe_);
  std::string failure;
  while (GstMessage* m = gst_bus_pop(bus)) {
    switch (GST_MESSAGE_TYPE(m)) {
      case GST_MESSAGE_ERROR:
      case GST_MESSAGE_WARNING: {
        const bool fatal = GST_MESSAGE_TYPE(m) == GST_MESSAGE_ERROR;
        GError* err = nullptr;
        gchar* debug = nullptr;
        fatal ? gst_message_parse_error(m, &err, &debug) : gst_message_parse_warning(m, &err, &debug);
        // Without a network every packet gives the same warning; once a minute is enough for the log
        if (fatal || lastWarning_ != err->message || now - warnedAt_ > 60) {
          logf("%s: %s: %s (%s)", cfg_.name.c_str(), fatal ? "error" : "warning", err->message, debug ? debug : "");
          if (!fatal) lastWarning_ = err->message, warnedAt_ = now;
        }
        if (fatal && failure.empty()) failure = explain(err, debug, cfg_);
        g_error_free(err);
        g_free(debug);
        break;
      }
      case GST_MESSAGE_EOS:
        if (failure.empty()) failure = "The source ended.";
        break;
      case GST_MESSAGE_LATENCY:
        gst_bin_recalculate_latency(GST_BIN(pipe_));
        break;
      case GST_MESSAGE_ELEMENT: {
        const GstStructure* s = gst_message_get_structure(m);
        if (!gst_structure_has_name(s, "level")) break;
        const GValue* v = gst_structure_get_value(s, "peak");
        const auto* a = static_cast<GValueArray*>(g_value_get_boxed(v));
        double db = -100;
        G_GNUC_BEGIN_IGNORE_DEPRECATIONS
        for (guint i = 0; i < a->n_values; ++i) db = std::max(db, g_value_get_double(g_value_array_get_nth(const_cast<GValueArray*>(a), i)));
        G_GNUC_END_IGNORE_DEPRECATIONS
        const double level = std::clamp((db + 54) / 54, 0.0, 1.0);
        stats_.level = std::max(level, stats_.level * 0.8);
        changed = true;
        break;
      }
      default: break;
    }
    gst_message_unref(m);
  }
  gst_object_unref(bus);

  if (cfg_.kind == Kind::SendScreen) repeatPicture();
  const uint64_t bytes = tap_->bytes;
  // Some encoders accept everything and then never deliver.
  const bool silentEncoder = cfg_.kind == Kind::SendScreen && !everLive_ && bytes == 0 && plan_ + 1 < plans_.size() &&
                             tap_->firstAt && g_get_monotonic_time() - tap_->firstAt > 5 * G_USEC_PER_SEC;
  if (!failure.empty() || silentEncoder) {
    if (!everLive_ && plan_ + 1 < plans_.size()) {
      logf("%s: %s didn't work (%s), trying the next", cfg_.name.c_str(), encoder_.c_str(), failure.empty() ? "no picture came out" : failure.c_str());
      std::string error;
      do {
        teardown();
        ++plan_;
        if (tryLaunch(error)) return true;
      } while (plan_ + 1 < plans_.size());
      failure = error;
    }
    broke(failure, true);
    return true;
  }

  if (now - lastSecond_ >= 1) {
    // The default changed, or the chosen device came back
    SoundPick best = sound_;
    if (!cfg_.madeUp && virtualDevicesSupported()) {
      if (cfg_.kind == Kind::SendSound && !device_) best = pickInput(cfg_.device);
      if (cfg_.kind == Kind::ReceiveSound && (!device_ || cfg_.alsoSpeakers)) {
        const SoundPick out = pickOutput(cfg_.device);
        if (device_ && heard_ != out.problem.empty()) {  // speakers came or went
          teardown();
          waitForStops();  // it holds the port
          launch();
          return true;
        }
        if (!device_ || heard_) best = out;
      }
    }
    if (best.id != sound_.id && (!best.id.empty() || !best.problem.empty() || !isSend(cfg_.kind))) {
      std::string error;
      teardown();
      if (!isSend(cfg_.kind)) waitForStops();
      if (!tryLaunch(error)) broke(error, true);
      else logf("%s: uses %s now", cfg_.name.c_str(), sound_.label.c_str());
      return true;
    }
    if (best.id == sound_.id) sound_ = best;
    const double dt = now - lastSecond_;
    const uint64_t frames = tap_->frames;
    stats_.kbps = static_cast<double>(bytes - bytesSeen_) * 8 / 1000 / dt;
    stats_.fps = static_cast<double>(frames - framesSeen_) / dt;
    const bool moving = bytes > bytesSeen_;
    bytesSeen_ = bytes, framesSeen_ = frames, lastSecond_ = now;
    stats_.history.push_back(static_cast<float>(stats_.kbps));
    if (stats_.history.size() > 60) stats_.history.pop_front();
    // A device that went away while this one started: the sound system took its default instead.
    if (moving && state_ == State::Starting && cfg_.kind == Kind::SendSound && !sound_.id.empty()) {
      gchar* current = nullptr;
      if (Element in = child(pipe_, "src"); in && hasProperty(in.get(), "current-device")) g_object_get(in.get(), "current-device", &current, nullptr);
      const bool echo = current && sound_.id != current && isOwnDevice(current);
      g_free(current);
      if (echo) return broke("The microphone went away.", true), true;
    }
    if (moving) {
      if (!everLive_ || state_ == State::Starting) liveSince_ = now;
      everLive_ = true;
      retries_ = 0;
      if (state_ != State::Live) set(State::Live);
    } else if (state_ == State::Live || now - launchedAt_ > 2) {
      stats_.level = 0;
      if (state_ != State::Waiting) set(State::Waiting);
    }
    stats_.seconds = state_ == State::Live ? now - liveSince_ : 0;
    if (Element j = child(pipe_, "jitter")) {
      GstStructure* s = nullptr;
      g_object_get(j.get(), "stats", &s, nullptr);
      if (s) {
        guint64 lost = 0;
        gst_structure_get_uint64(s, "num-lost", &lost);
        stats_.lost = static_cast<int64_t>(lost);
        gst_structure_free(s);
      }
    }
    // A still screen has few frames, so counting them isn't enough to give late viewers a key frame.
    if (cfg_.kind == Kind::SendScreen && now - lastKey_ >= 2) {
      if (frames - framesAtKey_ < static_cast<uint64_t>(cfg_.fps * 3 / 2))
        if (Element e = child(pipe_, "venc"))
          gst_element_send_event(e.get(), gst_video_event_new_upstream_force_key_unit(GST_CLOCK_TIME_NONE, TRUE, 0));
      lastKey_ = now, framesAtKey_ = frames;
    }
    changed = true;
  }
  return changed;
}

// A screen on which nothing moves sends no pictures. Viewers who join then, and the live view, still
// need one, so the last picture goes round again a few times per second.
void Stream::repeatPicture() {
  if (!tap_->firstAt || g_get_monotonic_time() - tap_->lastAt < 240000) return;
  GstClock* clock = gst_element_get_clock(pipe_);
  Element tee = child(pipe_, "t");
  if (!clock || !tee) return;
  GstBuffer* again = nullptr;
  {
    std::lock_guard lock(tap_->lastMutex);
    if (tap_->last) again = gst_buffer_copy(tap_->last);
  }
  const GstClockTime now = gst_clock_get_time(clock), base = gst_element_get_base_time(pipe_);
  gst_object_unref(clock);
  if (!again) return;
  const GstClockTime before = GST_BUFFER_PTS(again);
  // A new picture may be on its way with a time a little before now; this one has to stay behind it
  GST_BUFFER_PTS(again) = std::max(before + GST_MSECOND, now > base + 100 * GST_MSECOND ? now - base - 100 * GST_MSECOND : 0);
  GstPad* pad = gst_element_get_static_pad(tee.get(), "sink");
  gst_pad_chain(pad, again);
  gst_object_unref(pad);
}

void Stream::setView(View v) {
  if (v == view_) return;
  view_ = v;
  applyView();
}

void Stream::applyView() {
  if (!pipe_ || !tap_) return;
  Element valve = child(pipe_, "pvalve"), caps = child(pipe_, "pcaps");
  if (!valve) return;
  if (view_ != View::Off) {
    const bool large = view_ != View::Small;
    GstCaps* c = gst_caps_new_simple("video/x-raw", "format", G_TYPE_STRING, "BGRA", "pixel-aspect-ratio", GST_TYPE_FRACTION, 1, 1, nullptr);
    if (view_ != View::Full) gst_caps_set_simple(c, "width", G_TYPE_INT, large ? 1920 : 480, "height", G_TYPE_INT, large ? 1080 : 270, nullptr);
    g_object_set(caps.get(), "caps", c, nullptr);
    gst_caps_unref(c);
    tap_->showEvery = large ? 14000 : 62000;
  }
  gboolean closed = TRUE;
  g_object_get(valve.get(), "drop", &closed, nullptr);
  if (closed && view_ != View::Off) tap_->needKey = true;
  g_object_set(valve.get(), "drop", view_ == View::Off, nullptr);
}

bool Stream::takeFrame(Frame& out) {
  if (!tap_) return false;
  std::lock_guard lock(tap_->mutex);
  if (!tap_->fresh) return false;
  tap_->fresh = false;
  std::swap(out, tap_->frame);
  return true;
}

void Stream::setMeter(bool on) {
  meter_ = on;
  if (!pipe_) return;
  if (Element l = child(pipe_, "level")) g_object_set(l.get(), "post-messages", on, nullptr);
  if (!on) stats_.level = 0;
}

}  // namespace kk

#include "core/pipeline.h"

#include <gst/gst.h>

#include <algorithm>
#include <cstdio>

namespace kk {
namespace {

std::string num(long long v) { return std::to_string(v); }

std::string sizeCaps(const StreamConfig& c) {
  if (c.width <= 0) return {};  // as it comes
  return ",width=" + num(c.width) + ",height=" + num(c.height) + ",pixel-aspect-ratio=1/1";
}

// A window can have any size, but the encoders only take even ones.
const std::string kEven = ",width=[2,16384,2],height=[2,16384,2],pixel-aspect-ratio=1/1";

// With the valve closed this branch costs nothing: no conversion, no copies.
std::string previewBranch(bool onGpu) {
  const std::string convert = onGpu ? "vapostproc" : "videoconvertscale";
  return " t. ! valve name=pvalve drop=true ! queue max-size-buffers=1 max-size-bytes=0 max-size-time=0 leaky=downstream"
         " name=pgate ! " + convert +
         " ! capsfilter name=pcaps caps=video/x-raw,format=BGRA,width=480,height=270,pixel-aspect-ratio=1/1"
         " ! appsink name=psink max-buffers=1 drop=true sync=false async=false";
}

std::string screenSource(const StreamConfig& c, const ScreenSource& s, const HasElement& has) {
  const std::string cursor = c.showCursor ? "true" : "false";
  if (c.madeUp) return "videotestsrc name=src is-live=true pattern=ball ! video/x-raw,width=1920,height=1080,framerate=" + num(c.fps) + "/1";
  switch (s.type) {
    case ScreenSource::Type::PipeWire:
      // A still screen sends nothing. Stream repeats the last picture then, see Tap::keep.
      return "pipewiresrc name=src do-timestamp=true path=" + num(s.node) +
             (s.fd >= 0 ? " fd=" + num(s.fd) : "") +
             // Most desktops leave out the shape of a pixel. Left open it becomes 1/2147483647, and no size can be worked out from that.
             " ! capsfilter caps=\"video/x-raw(ANY),pixel-aspect-ratio=1/1\"";
    case ScreenSource::Type::X11:
      return "ximagesrc name=src use-damage=false show-pointer=" + cursor + " screen-num=" + num(c.screenIndex) +
             " ! video/x-raw,framerate=" + num(c.fps) + "/1";
    case ScreenSource::Type::Windows:
      if (!has("d3d11screencapturesrc"))  // no graphics driver, or a Windows older than 10
        return "gdiscreencapsrc name=src cursor=" + cursor + " monitor=" + num(c.screenIndex) + " ! video/x-raw,framerate=" + num(std::min(c.fps, 60)) + "/1";
      return "d3d11screencapturesrc name=src capture-api=wgc monitor-index=" + num(c.screenIndex) +
             " show-cursor=" + cursor + " ! video/x-raw(memory:D3D11Memory),framerate=" + num(c.fps) + "/1 ! d3d11download";
    case ScreenSource::Type::Mac:
      return "avfvideosrc name=src capture-screen=true capture-screen-cursor=" + cursor +
             " device-index=" + num(c.screenIndex) + " ! video/x-raw,framerate=" + num(c.fps) + "/1";
    case ScreenSource::Type::Test:
      break;
  }
  return "videotestsrc name=src is-live=true pattern=ball ! video/x-raw,width=1280,height=720,framerate=60/1";
}

struct Encoder {
  const char* id;
  const char* element;
  const char* label;
};

// In the order "automatic" tries them. An id can have more than one element.
const Encoder kEncoders[] = {
#if defined(_WIN32)
    {"nv", "nvh264enc", "NVIDIA graphics card"},
    {"amf", "amfh264enc", "AMD graphics card"},
    {"qsv", "qsvh264enc", "Intel graphics card"},
    {"mf", "mfh264enc", "Windows video encoder"},
#elif defined(__APPLE__)
    {"vt", "vtenc_h264_hw", "Mac video encoder"},
#else
    {"nv", "nvh264enc", "NVIDIA graphics card"},
    {"va", "vah264enc", "Graphics card (VA-API)"},
    {"va", "vah264lpenc", "Graphics card (VA-API)"},
    {"qsv", "qsvh264enc", "Intel graphics card (QSV)"},
#endif
    {"x264", "x264enc", "Processor (x264)"},
    {"x264", "openh264enc", "Processor (OpenH264)"},
};

std::string encoderText(const StreamConfig& c, const std::string& e) {
  const std::string kbps = num(c.videoKbps), gop = num(c.fps * 2), q = num(c.quality);
  const bool cqp = c.rateControl == "cqp";
  std::string profile = c.profile, s;
  if (e == "x264enc") {
    s = "x264enc name=venc speed-preset=" + c.speedPreset + " key-int-max=" + gop + " vbv-buf-capacity=300";
    s += cqp ? " pass=quant quantizer=" + q : " bitrate=" + kbps;
    if (c.tune == "film" || c.tune == "animation" || c.tune == "grain") s += " tune=zerolatency psy-tune=" + c.tune;
    else if (c.tune != "none") s += " tune=" + c.tune;
    s += " bframes=0";  // frames that wait for later ones add delay
    if (cqp && c.quality == 0) return s + " ! video/x-h264";  // without loss, for which H.264 has a profile of its own
  } else if (e == "openh264enc") {
    s = "openh264enc name=venc usage-type=screen rate-control=bitrate bitrate=" + num(c.videoKbps * 1000LL) + " gop-size=" + gop;
    profile = "baseline";
  } else if (e == "vah264enc" || e == "vah264lpenc") {
    s = e + " name=venc key-int-max=" + gop + " rate-control=" + c.rateControl;
    if (e == "vah264enc") s += " b-frames=0";
    s += cqp ? " qpi=" + q + " qpp=" + q : " bitrate=" + kbps;
    if (profile == "baseline") profile = "constrained-baseline";
  } else if (e == "nvh264enc") {
    s = "nvh264enc name=venc zerolatency=true bframes=0 gop-size=" + gop + " rc-mode=" + (cqp ? "constqp" : c.rateControl);
    s += cqp ? " qp-const=" + q : " bitrate=" + kbps;
  } else if (e == "qsvh264enc") {
    s = "qsvh264enc name=venc low-latency=true b-frames=0 gop-size=" + gop + " rate-control=" + c.rateControl;
    const std::string best = num(std::max(c.quality, 1));  // here 0 means that the driver chooses
    s += cqp ? " qp-i=" + best + " qp-p=" + best : " bitrate=" + kbps;
  } else if (e == "amfh264enc") {
    s = "amfh264enc name=venc usage=low-latency gop-size=" + gop + " rate-control=" + (cqp ? "cqp" : c.rateControl);
    s += cqp ? " qp-i=" + q + " qp-p=" + q : " bitrate=" + kbps;
  } else if (e == "mfh264enc") {
    s = "mfh264enc name=venc low-latency=true bframes=0 gop-size=" + gop + " bitrate=" + kbps + " rc-mode=" + (c.rateControl == "vbr" ? "pcvbr" : "cbr");
  } else {  // vtenc_h264_hw
    s = e + " name=venc realtime=true allow-frame-reordering=false max-keyframe-interval=" + gop + " bitrate=" + kbps;
  }
  return s + " ! video/x-h264,profile=" + profile;
}

std::string videoOut(const StreamConfig& c) {
  // SPS and PPS with every key frame: a viewer can join at any moment.
  return " ! h264parse config-interval=-1 ! rtph264pay name=pay pt=96 config-interval=-1 aggregate-mode=zero-latency"
         " ! queue max-size-buffers=0 max-size-time=0 max-size-bytes=8388608"
         " ! udpsink name=sink sync=false async=false port=" + num(c.port) +
         " buffer-size=" + num(c.socketBuffer ? c.socketBuffer : 2 << 20);
}

std::vector<Plan> sendScreen(const StreamConfig& c, const ScreenSource& src, const HasElement& has) {
  const std::string head = screenSource(c, src, has);
  const std::string rate = " ! queue max-size-buffers=2 max-size-bytes=0 max-size-time=0 leaky=downstream"
                           " ! videorate drop-only=true max-rate=" + num(c.fps);
  const std::string toEncoder = " ! tee name=t t. ! queue max-size-buffers=2 max-size-bytes=0 max-size-time=0 ! ";

  std::vector<const Encoder*> order;
  auto add = [&](const std::string& id) {
    for (const auto& e : kEncoders)
      if (id == e.id && has(e.element)) order.push_back(&e);
  };
  if (c.encoder == "auto") {
    for (const char* id : {"nv", "va", "amf", "qsv", "mf", "vt"}) add(id);
  } else if (c.encoder != "x264") {
    add(c.encoder);
  }
  add("x264");  // always the last resort

  std::vector<Plan> plans;
  for (const Encoder* e : order) {
    const std::string element = e->element;
    const bool va = element.rfind("va", 0) == 0, soft = std::string(e->id) == "x264";
    const std::string enc = encoderText(c, element);
    if (va && has("vapostproc"))  // the picture never leaves the graphics card
      plans.push_back({head + rate + " ! vapostproc ! video/x-raw(memory:VAMemory),format=NV12" + sizeCaps(c) + toEncoder + enc +
                           videoOut(c) + previewBranch(true),
                       e->label, true});
    plans.push_back({head + (src.type == ScreenSource::Type::PipeWire ? " ! video/x-raw" : "") + rate +
                         " ! videoconvertscale n-threads=2 ! video/x-raw,format=" + (soft ? "I420" : "NV12") + (c.width > 0 ? sizeCaps(c) : kEven) + toEncoder + enc +
                         videoOut(c) + previewBranch(false),
                     e->label, !soft});
  }
  return plans;
}

// The times of the sound system itself. It wants microseconds.
std::string soundTimes(const StreamConfig& c, int bufferMs, int latencyMs) {
  const int buffer = c.outputDelayMs ? c.outputDelayMs : std::max(bufferMs, 2 * c.latencyMs);
  const int latency = c.latencyMs ? c.latencyMs : std::max(buffer / 6, latencyMs);
  if (!buffer && !latency) return {};
  return " buffer-time=" + num((buffer ? buffer : 2 * latency) * 1000LL) + " latency-time=" + num((buffer ? std::min(latency, buffer) : latency) * 1000LL);
}

std::string soundSource(const StreamConfig& c) {
  if (c.madeUp) return "audiotestsrc name=src is-live=true volume=0.3 ! audio/x-raw,rate=48000,channels=2";
#if defined(_WIN32)
  const std::string times = soundTimes(c, 0, 0);
  return "wasapi2src name=src" + (times.empty() ? " low-latency=true" : times);
#elif defined(__APPLE__)
  return "osxaudiosrc name=src" + soundTimes(c, 0, 0);
#else
  // pipewiresrc made sound choppy here before, so sound goes through the PulseAudio interface.
  return "pulsesrc name=src" + soundTimes(c, 60, 5);
#endif
}

std::string soundSink(const StreamConfig& c) {
  if (c.madeUp) return "fakesink name=sink sync=true";
#if defined(_WIN32)
  return "wasapi2sink name=sink" + soundTimes(c, 0, 0);
#elif defined(__APPLE__)
  return "osxaudiosink name=sink" + soundTimes(c, 0, 0);
#else
  return "pulsesink name=sink" + soundTimes(c, 60, 5);
#endif
}

// Sound servers don't agree on where the speakers of a 5.1 set are; the encoders are strict about it.
std::string layout(const StreamConfig& c) {
  const char* mask = nullptr;
  switch (c.channels) {
    case 3: mask = "0x7"; break;
    case 4: mask = c.codec == "opus" ? "0x33" : "0x107"; break;
    case 5: mask = "0x37"; break;
    case 6: mask = "0x3f"; break;
    case 7: mask = c.codec == "opus" ? "0xd0f" : "0x13f"; break;
    case 8: mask = "0xc3f"; break;
    default: break;
  }
  return "audio/x-raw,channels=" + num(c.channels) + ",rate=" + num(c.sampleRate) +
         (mask ? std::string(",channel-mask=(bitmask)") + mask : std::string());
}

const char* kLevel = " ! level name=level interval=66000000 post-messages=false";

Plan sendSound(const StreamConfig& c) {
  std::string s = soundSource(c) + " ! queue max-size-time=200000000 leaky=downstream ! audioconvert ! audioresample"
                  " ! " + layout(c) + kLevel;
  if (c.codec == "opus") {
    const char* type = c.opusMode == "voip" ? "voice" : c.opusMode == "lowdelay" ? "restricted-lowdelay" : "generic";
    s += " ! audioconvert ! opusenc frame-size=" + num(c.opusMode == "lowdelay" ? 10 : 20) + " audio-type=" + type + " bitrate=" + num(c.audioKbps * 1000LL) +
         " ! rtpopuspay name=pay pt=97";
  } else {
    s += " ! audioconvert ! avenc_aac bitrate=" + num(c.audioKbps * 1000LL) + " ! aacparse ! rtpmp4gpay name=pay pt=96";
  }
  s += " ! udpsink name=sink sync=false async=false port=" + num(c.port) +
       (c.socketBuffer ? " buffer-size=" + num(c.socketBuffer) : "");
  return {s, "", false};
}

std::string receiveHead(const StreamConfig& c, int buffer) {
  // Without reuse=false a second program on the same port silently takes the data away.
  return "udpsrc name=src reuse=false port=" + num(c.port) + " buffer-size=" + num(c.socketBuffer ? c.socketBuffer : buffer) +
         " ! rtpjitterbuffer name=jitter do-lost=true latency=" +
         num(c.delayMs) + " ! ";
}

Plan receiveSound(const StreamConfig& c) {
  std::string s = receiveHead(c, 1 << 20);
  s += c.codec == "opus" ? "rtpopusdepay ! opusdec plc=true" : "rtpmp4gdepay ! aacparse ! avdec_aac";
  s += std::string(" ! audioconvert ! audioresample") + kLevel;
  const std::string q = " ! queue max-size-time=500000000 leaky=downstream ! audioconvert ! audioresample ! ";
  s += q + soundSink(c);
  return {s, "", false};
}

Plan receiveScreen(const StreamConfig& c) {
  // Decoding stops with the view closed: the valve sits before the decoder and opens on a key frame.
  return {receiveHead(c, 4 << 20) +
              "rtph264depay ! h264parse config-interval=-1 ! valve name=pvalve drop=true"
              " ! queue max-size-buffers=0 max-size-bytes=16777216 max-size-time=0 ! avdec_h264 max-threads=4"
              " ! queue name=pgate max-size-buffers=2 max-size-bytes=0 max-size-time=0 leaky=downstream ! videoconvertscale n-threads=2"
              " ! capsfilter name=pcaps caps=video/x-raw,format=BGRA,width=480,height=270,pixel-aspect-ratio=1/1"
              " ! appsink name=psink max-buffers=1 drop=true sync=false async=false",
          "", false};
}

// The two bytes that tell an AAC decoder the rate and channels.
std::string aacConfig(int rate, int channels) {
  const int idx = rate == 96000 ? 0 : rate == 44100 ? 4 : 3;
  // AAC has no number for seven channels. It lists the speakers instead, in the way FFmpeg does.
  if (channels == 7) return std::string(idx == 0 ? "10000408" : idx == 4 ? "12000508" : "118004c8") + "48002000c44000";
  const int layout = channels == 8 ? 7 : channels;
  const int v = (2 << 11) | (idx << 7) | (layout << 3);
  char b[8];
  std::snprintf(b, sizeof b, "%04x", v);
  return b;
}

}  // namespace

bool gstHasElement(const char* name) {
  GstElementFactory* f = gst_element_factory_find(name);
  if (f) gst_object_unref(f);
  return f != nullptr;
}

std::vector<Plan> plansFor(const StreamConfig& raw, const ScreenSource& src, const HasElement& has) {
  StreamConfig c = raw;
  clamp(c);
  switch (c.kind) {
    case Kind::SendScreen: return sendScreen(c, src, has);
    case Kind::SendSound: return {sendSound(c)};
    case Kind::ReceiveSound: return {receiveSound(c)};
    case Kind::ReceiveScreen: return {receiveScreen(c)};
  }
  return {};
}

std::vector<EncoderChoice> availableEncoders(const HasElement& has) {
  std::vector<EncoderChoice> out{{"auto", "Automatic (fastest one that works)"}};
  for (const auto& e : kEncoders)
    if (has(e.element) && std::none_of(out.begin(), out.end(), [&](auto& o) { return std::string(o.id) == e.id; }))
      out.push_back({e.id, e.label});
  return out;
}

namespace {
struct OpusLayout {
  const char *streams, *coupled, *mapping;
};
// More than two channels need the layout, in the order GStreamer's own sender uses.
const OpusLayout* opusLayout(int channels) {
  static const OpusLayout all[] = {{"2", "1", "0,2,1"}, {"2", "2", "0,1,2,3"}, {"3", "2", "0,4,1,2,3"},
                                   {"4", "2", "0,4,1,2,3,5"}, {"4", "3", "0,4,1,2,3,5,6"}, {"5", "3", "0,6,1,4,5,2,3,7"}};
  return channels > 2 && channels <= 8 ? &all[channels - 3] : nullptr;
}
}  // namespace

std::string incomingCaps(const StreamConfig& c, int payload) {
  std::string s = "application/x-rtp";
  if (c.kind == Kind::ReceiveScreen) {
    s += ",media=video,clock-rate=90000,encoding-name=H264";
  } else if (c.codec == "opus") {
    s += ",media=audio,clock-rate=48000,encoding-name=OPUS";
    if (const OpusLayout* l = opusLayout(c.channels))
      s = "application/x-rtp,media=audio,clock-rate=48000,encoding-name=MULTIOPUS,encoding-params=(string)" + num(c.channels) +
          ",num_streams=(string)" + l->streams + ",coupled_streams=(string)" + l->coupled + ",channel_mapping=(string)\"" + l->mapping + "\"";
  } else {
    s += ",media=audio,clock-rate=" + num(c.sampleRate) + ",encoding-name=MPEG4-GENERIC,encoding-params=(string)" + num(c.channels) +
         ",streamtype=(string)5,profile-level-id=(string)2,mode=(string)AAC-hbr,sizelength=(string)13,indexlength=(string)3,"
         "indexdeltalength=(string)3,config=(string)" + aacConfig(c.sampleRate, c.channels);
  }
  if (payload >= 0) s += ",payload=" + num(payload);
  return s;
}

std::string sdpFor(const StreamConfig& c) {
  const bool v6 = c.host.find(':') != std::string::npos;
  const std::string any = v6 ? "IP6 ::" : "IP4 0.0.0.0";
  std::string s = "v=0\no=- 0 0 IN " + any + "\ns=" + (c.name.empty() ? "KK Caster" : c.name) + "\nc=IN " + any + "\nt=0 0\n";
  const std::string port = num(c.port);
  if (isVideo(c.kind)) return s + "m=video " + port + " RTP/AVP 96\na=rtpmap:96 H264/90000\na=fmtp:96 packetization-mode=1\n";
  if (const OpusLayout* l = opusLayout(c.channels); l && c.codec == "opus")
    return s + "m=audio " + port + " RTP/AVP 97\na=rtpmap:97 multiopus/48000/" + num(c.channels) + "\na=fmtp:97 num_streams=" + l->streams +
           ";coupled_streams=" + l->coupled + ";channel_mapping=" + l->mapping + "\n";
  if (c.codec == "opus") return s + "m=audio " + port + " RTP/AVP 97\na=rtpmap:97 opus/48000/2\n";
  return s + "m=audio " + port + " RTP/AVP 96\na=rtpmap:96 MPEG4-GENERIC/" + num(c.sampleRate) + "/" + num(c.channels) +
         "\na=fmtp:96 streamtype=5;profile-level-id=2;mode=AAC-hbr;sizelength=13;indexlength=3;indexdeltalength=3;config=" +
         aacConfig(c.sampleRate, c.channels) + "\n";
}

}  // namespace kk

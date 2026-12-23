// Sound devices on Linux, directly in PipeWire. The devices and links belong to our connection, so
// they are gone the moment the app is, even after a crash.
#include <pipewire/extensions/metadata.h>
#include <pipewire/pipewire.h>
#include <spa/utils/dict.h>
#include <spa/utils/result.h>

#include <cstring>
#include <map>
#include <mutex>
#include <nlohmann/json.hpp>
#include <set>

#include "core/config.h"
#include "core/log.h"
#include "platform/platform.h"

namespace kk {
namespace {

struct Node {
  std::string name, label, mediaClass, mark;
  int priority = 0;
};
struct Port {
  uint32_t node = 0;
  std::string name, channel;
  bool output = false, monitor = false;
};

const char* get(const spa_dict* d, const char* key) {
  const char* v = d ? spa_dict_lookup(d, key) : nullptr;
  return v ? v : "";
}

// A connection to PipeWire that keeps a list of what is there.
class Graph {
 public:
  Graph() {
    static const bool once = (pw_init(nullptr, nullptr), true);
    (void)once;
    loop_ = pw_thread_loop_new("kk-sound", nullptr);
    if (!loop_) return;  // PipeWire isn't installed here
    ctx_ = pw_context_new(pw_thread_loop_get_loop(loop_), nullptr, 0);
    if (!ctx_ || pw_thread_loop_start(loop_) < 0) return;
    pw_thread_loop_lock(loop_);
    core_ = pw_context_connect(ctx_, pw_properties_new(PW_KEY_APP_NAME, "KK Caster", nullptr), 0);
    if (core_) {
      static const pw_core_events coreEvents = [] {
        pw_core_events e{};
        e.version = PW_VERSION_CORE_EVENTS;
        e.done = [](void* p, uint32_t, int seq) {
          auto* g = static_cast<Graph*>(p);
          if (seq == g->pending_) g->answered_ = true, pw_thread_loop_signal(g->loop_, false);
        };
        e.error = [](void* p, uint32_t id, int, int res, const char* message) {
          auto* g = static_cast<Graph*>(p);
          logf("PipeWire: %s (%s)", message, spa_strerror(res));
          if (id == PW_ID_CORE) g->broken_ = true, pw_thread_loop_signal(g->loop_, false);
          if (res != -EPIPE) g->failed_ = true;
        };
        return e;
      }();
      static const pw_registry_events registryEvents = [] {
        pw_registry_events e{};
        e.version = PW_VERSION_REGISTRY_EVENTS;
        e.global = [](void* p, uint32_t id, uint32_t, const char* type, uint32_t, const spa_dict* d) { static_cast<Graph*>(p)->add(id, type, d); };
        e.global_remove = [](void* p, uint32_t id) { static_cast<Graph*>(p)->remove(id); };
        return e;
      }();
      pw_core_add_listener(core_, &coreHook_, &coreEvents, this);
      registry_ = pw_core_get_registry(core_, PW_VERSION_REGISTRY, 0);
      pw_registry_add_listener(registry_, &registryHook_, &registryEvents, this);
      sync();
    }
    pw_thread_loop_unlock(loop_);
  }
  virtual ~Graph() { close(); }

  bool ok() const { return core_ && !broken_; }
  void lock() { pw_thread_loop_lock(loop_); }
  void unlock() { pw_thread_loop_unlock(loop_); }

  // Waits until PipeWire has handled everything asked so far. Call with the lock held.
  void sync() {
    answered_ = false;
    pending_ = pw_core_sync(core_, PW_ID_CORE, 0);
    while (!answered_ && !broken_)
      if (pw_thread_loop_timed_wait(loop_, 3) != 0) broken_ = true;
  }

  std::map<uint32_t, Node> nodes;
  std::map<uint32_t, Port> ports;

  // The names of the default source and sink. The source can be a speaker whose sound is recorded. Asked anew every time:
  // older versions of PipeWire don't tell everyone about a change. Call with the lock held.
  std::pair<std::string, std::string> defaults() {
    default_ = {};
    if (metadataId_ == PW_ID_ANY) return default_;
    pw_metadata* m = static_cast<pw_metadata*>(pw_registry_bind(registry_, metadataId_, PW_TYPE_INTERFACE_Metadata, PW_VERSION_METADATA, 0));
    if (!m) return default_;
    static const pw_metadata_events events = [] {
      pw_metadata_events e{};
      e.version = PW_VERSION_METADATA_EVENTS;
      e.property = [](void* p, uint32_t, const char* key, const char*, const char* value) {
        const bool source = key && !std::strcmp(key, "default.audio.source");
        if (!source && (!key || std::strcmp(key, "default.audio.sink"))) return 0;
        const auto v = nlohmann::json::parse(value ? value : "", nullptr, false);
        if (v.is_object() && v.contains("name") && v["name"].is_string()) {
          auto& d = static_cast<Graph*>(p)->default_;
          (source ? d.first : d.second) = v["name"].get<std::string>();
        }
        return 0;
      };
      return e;
    }();
    spa_hook hook{};
    pw_metadata_add_listener(m, &hook, &events, this);
    sync();
    spa_hook_remove(&hook);
    pw_proxy_destroy(reinterpret_cast<pw_proxy*>(m));
    return default_;
  }

 protected:
  virtual void changed() {}
  void close() {
    if (!loop_) return;
    pw_thread_loop_stop(loop_);
    if (registry_) spa_hook_remove(&registryHook_), pw_proxy_destroy(reinterpret_cast<pw_proxy*>(registry_));
    if (core_) spa_hook_remove(&coreHook_), pw_core_disconnect(core_);
    if (ctx_) pw_context_destroy(ctx_);
    pw_thread_loop_destroy(loop_);
    loop_ = nullptr;
  }
  pw_core* core_ = nullptr;
  bool failed_ = false;

 private:
  void add(uint32_t id, const char* type, const spa_dict* d) {
    if (!std::strcmp(type, PW_TYPE_INTERFACE_Node)) {
      Node n{get(d, PW_KEY_NODE_NAME), get(d, PW_KEY_NODE_DESCRIPTION), get(d, PW_KEY_MEDIA_CLASS), get(d, PW_KEY_OBJECT_PATH),
             std::atoi(get(d, PW_KEY_PRIORITY_SESSION))};
      if (n.label.empty()) n.label = n.name;
      nodes[id] = n;
    } else if (!std::strcmp(type, PW_TYPE_INTERFACE_Port)) {
      ports[id] = Port{static_cast<uint32_t>(std::atoi(get(d, PW_KEY_NODE_ID))), get(d, PW_KEY_PORT_NAME), get(d, PW_KEY_AUDIO_CHANNEL),
                       !std::strcmp(get(d, PW_KEY_PORT_DIRECTION), "out"), !std::strcmp(get(d, PW_KEY_PORT_MONITOR), "true")};
    } else {
      if (!std::strcmp(type, PW_TYPE_INTERFACE_Metadata) && !std::strcmp(get(d, PW_KEY_METADATA_NAME), "default")) metadataId_ = id;
      return;
    }
    changed();
  }
  void remove(uint32_t id) {
    if (id == metadataId_) metadataId_ = PW_ID_ANY;
    if (nodes.erase(id) || ports.erase(id)) changed();
  }

  pw_thread_loop* loop_ = nullptr;
  pw_context* ctx_ = nullptr;
  pw_registry* registry_ = nullptr;
  uint32_t metadataId_ = PW_ID_ANY;
  std::pair<std::string, std::string> default_;
  spa_hook coreHook_{}, registryHook_{};
  int pending_ = -1;
  bool answered_ = false, broken_ = false;
};

const char* positions(int channels) {
  switch (channels) {
    case 1: return "MONO";
    case 3: return "FL,FR,FC";
    case 4: return "FL,FR,RL,RR";
    case 5: return "FL,FR,FC,RL,RR";
    case 6: return "FL,FR,FC,LFE,RL,RR";
    case 7: return "FL,FR,FC,LFE,RC,SL,SR";
    case 8: return "FL,FR,FC,LFE,RL,RR,SL,SR";
    default: return "FL,FR";
  }
}

// The devices this app made and still has.
std::mutex gOwnMutex;
std::multiset<std::string> gOwn;
bool isOwn(const std::string& name) {
  std::lock_guard lock(gOwnMutex);
  return gOwn.count(name) > 0;
}

// The device, plus the links that feed it. When a stream restarts and its ports come back, they are linked again.
class PipeWireDevice : public Graph, public VirtualDevice {
 public:
  ~PipeWireDevice() override {
    close();
    std::lock_guard lock(gOwnMutex);
    for (auto& name : made_) gOwn.erase(gOwn.find(name));
  }
  std::string streamDevice() const override { return device_; }
  std::string streamMark() const override { return from_; }
  bool working() const override { return ok(); }

  bool make(const std::string& name, bool microphone, int channels, bool alsoSpeakers, std::string& error) {
    lock();
    for (auto& [id, n] : nodes)
      if (n.name == name && n.mediaClass.rfind("Audio/", 0) == 0) {  // streams may have the same name
        unlock();
        return error = "There already is a sound device called " + name + ". Is Qt-Caster still running?", false;
      }
    if (microphone) {
      // Names can be the same: of a stream and its device, or of two programs. These never are.
      to_ = "kk-caster/" + newId() + "/microphone";
      from_ = "kk-caster/" + newId() + "/sound";
      create(name, "Audio/Source/Virtual", channels, to_);
      // With the speakers the stream plays where it normally would, and is linked here as well.
      // Without them it plays into a quiet place.
      if (!alsoSpeakers) create(device_ = "kkc." + name, "Audio/Sink", channels, from_);
    } else {
      create(name, "Audio/Sink", channels, "kk-caster/" + newId() + "/speaker");
      device_ = name + ".monitor";
    }
    sync();
    sync();  // the ports come after the node
    const bool good = ok() && !failed_;
    changed();
    unlock();
    if (!good) error = "The sound system refused to make the device " + name + ".";
    return good;
  }

 private:
  void create(const std::string& name, const char* mediaClass, int channels, const std::string& mark) {
    {
      std::lock_guard lock(gOwnMutex);  // before it exists, so nobody can take it for someone else's
      gOwn.insert(name), made_.push_back(name);
    }
    // The same properties PipeWire's own null sink has, so other programs see no difference.
    pw_properties* p = pw_properties_new(PW_KEY_FACTORY_NAME, "support.null-audio-sink", PW_KEY_NODE_NAME, name.c_str(), PW_KEY_NODE_DESCRIPTION,
                                         name.c_str(), PW_KEY_MEDIA_CLASS, mediaClass, PW_KEY_OBJECT_PATH, mark.c_str(), "audio.position", positions(channels),
                                         "monitor.channel-volumes", "true", "monitor.passthrough", "true", nullptr);
    pw_properties_setf(p, "audio.channels", "%d", channels);
    pw_core_create_object(core_, "adapter", PW_TYPE_INTERFACE_Node, PW_VERSION_NODE, &p->dict, 0);
    pw_properties_free(p);
  }

  void changed() override {
    if (to_.empty() || !core_) return;
    std::map<std::string, uint32_t> in;
    uint32_t inNode = 0;
    for (auto& [id, port] : ports) {
      auto n = nodes.find(port.node);
      if (n != nodes.end() && !port.output && n->second.mark == to_) in[port.channel] = id, inNode = port.node;
    }
    if (in.empty()) return;
    std::set<std::pair<uint32_t, uint32_t>> now;
    for (auto& [id, port] : ports) {
      auto n = nodes.find(port.node);
      if (n == nodes.end() || !port.output || n->second.mark != from_) continue;
      auto target = in.find(port.channel);
      // With seven channels AAC calls the sides "rear", and the device calls them "side"
      if (target == in.end() && port.channel.size() == 2 && port.channel[0] == 'R') target = in.find("S" + port.channel.substr(1));
      if (target == in.end()) target = in.size() == 1 ? in.begin() : in.end();
      if (target == in.end()) continue;
      const std::pair key{id, target->second};
      now.insert(key);
      if (linked_.count(key)) continue;
      pw_properties* p = pw_properties_new(nullptr, nullptr);
      pw_properties_setf(p, PW_KEY_LINK_OUTPUT_NODE, "%u", port.node);
      pw_properties_setf(p, PW_KEY_LINK_OUTPUT_PORT, "%u", id);
      pw_properties_setf(p, PW_KEY_LINK_INPUT_NODE, "%u", inNode);
      pw_properties_setf(p, PW_KEY_LINK_INPUT_PORT, "%u", target->second);
      pw_core_create_object(core_, "link-factory", PW_TYPE_INTERFACE_Link, PW_VERSION_LINK, &p->dict, 0);
      pw_properties_free(p);
    }
    linked_ = std::move(now);
  }

  std::string device_;
  std::string from_, to_;  // marks: what is linked to what
  std::vector<std::string> made_;
  std::set<std::pair<uint32_t, uint32_t>> linked_;
};

}  // namespace

std::vector<AudioDevice> listAudioDevices(bool inputs) {
  std::vector<AudioDevice> out;
  Graph g;
  if (!g.ok()) return out;
  g.lock();
  for (auto& [id, n] : g.nodes) {
    const bool sink = n.mediaClass == "Audio/Sink" || n.mediaClass == "Audio/Duplex";
    if (n.name.rfind("kkc.", 0) == 0) continue;
    if (inputs && n.mediaClass.rfind("Audio/Source", 0) == 0) out.push_back({n.name, n.label});
    if (inputs && sink) out.push_back({n.name + ".monitor", "What plays on " + n.label});
    if (!inputs && sink) out.push_back({n.name, n.label});
  }
  g.unlock();
  return out;
}

bool isOwnDevice(const std::string& name) { return isOwn(name); }

namespace {
// One connection for all streams, kept open: they ask every second.
std::unique_ptr<Graph>& shared() {
  static std::unique_ptr<Graph> g;
  if (!g || !g->ok()) g = std::make_unique<Graph>();
  return g;
}
}  // namespace

SoundPick pickOutput(const std::string& chosen) {
  auto& g = shared();
  if (!g->ok()) return {chosen, "", false, ""};
  const Node* best = nullptr;
  bool ownIsDefault = false, onlyOwn = false;
  SoundPick r;
  g->lock();
  const std::string theDefault = g->defaults().second;
  for (auto& [id, n] : g->nodes) {
    if (n.mediaClass != "Audio/Sink" && n.mediaClass != "Audio/Duplex") continue;
    if (!chosen.empty() && n.name == chosen) r.id = n.name, r.label = n.label;
    if (isOwn(n.name)) {
      onlyOwn = true;
      ownIsDefault |= n.name == theDefault;
    } else if (!best || n.name == theDefault || (best->name != theDefault && n.priority > best->priority)) {
      best = &n;
    }
  }
  if (r.id.empty()) {
    r.missing = !chosen.empty();
    if (best) r.label = best->label;
    if (best && ownIsDefault) r.id = best->name;  // otherwise the system may choose and move it
    if (!best) r.problem = onlyOwn ? "The only speaker here is KK Caster's own, and that would echo." : "This computer has no speakers.";
  }
  g->unlock();
  return r;
}

SoundPick pickInput(const std::string& chosen) {
  auto& g = shared();
  // Without PipeWire there are no virtual microphones of ours either.
  if (!g->ok()) return {chosen, chosen, false, ""};

  auto isSource = [](const Node& n) { return n.mediaClass.rfind("Audio/Source", 0) == 0 || n.mediaClass == "Audio/Duplex"; };
  const Node* byDefault = nullptr;
  const Node* best = nullptr;
  bool onlyOwn = false;
  SoundPick r;
  g->lock();
  const std::string theDefault = g->defaults().first;
  for (auto& [id, n] : g->nodes) {
    const bool source = isSource(n), sink = n.mediaClass == "Audio/Sink" || n.mediaClass == "Audio/Duplex";
    if (!source && !sink) continue;
    if (!chosen.empty() && source && n.name == chosen) r.id = n.name, r.label = n.label;
    if (!chosen.empty() && sink && n.name + ".monitor" == chosen) r.id = chosen, r.label = "what plays on " + n.label;
    if (isOwn(n.name)) {
      onlyOwn |= source;
      continue;
    }
    if (n.name == theDefault) byDefault = &n;
    if (source && (!best || n.priority > best->priority)) best = &n;
  }
  if (r.id.empty()) {
    r.missing = !chosen.empty();
    if (const Node* n = byDefault ? byDefault : best) {
      const bool source = isSource(*n);
      r.id = source ? n->name : n->name + ".monitor";
      r.label = source ? n->label : "what plays on " + n->label;
    } else {
      r.problem = onlyOwn ? "The only microphone here is KK Caster's own, and that would echo." : "This computer has no microphone.";
    }
  }
  g->unlock();
  return r;
}

bool virtualDevicesSupported() { return true; }

std::unique_ptr<VirtualDevice> makeVirtualDevice(const VirtualDeviceWish& w, std::string& error) {
  auto d = std::make_unique<PipeWireDevice>();
  if (!d->ok()) return error = "A virtual device needs PipeWire, and it doesn't answer.", nullptr;
  if (!d->make(safeName(w.name), w.microphone, w.channels, w.alsoSpeakers, error)) return nullptr;
  return d;
}

}  // namespace kk

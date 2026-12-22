// Sound devices on Linux, directly in PipeWire. The devices and links belong to our connection, so
// they are gone the moment the app is, even after a crash.
#include <pipewire/pipewire.h>
#include <spa/utils/dict.h>
#include <spa/utils/result.h>
#include <unistd.h>

#include <cctype>
#include <cstring>
#include <map>
#include <set>

#include "core/log.h"
#include "platform/platform.h"

namespace kk {
namespace {

struct Node {
  std::string name, label, mediaClass;
  int pid = 0;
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
      Node n{get(d, PW_KEY_NODE_NAME), get(d, PW_KEY_NODE_DESCRIPTION), get(d, PW_KEY_MEDIA_CLASS), std::atoi(get(d, PW_KEY_APP_PROCESS_ID))};
      if (n.label.empty()) n.label = n.name;
      nodes[id] = n;
    } else if (!std::strcmp(type, PW_TYPE_INTERFACE_Port)) {
      ports[id] = Port{static_cast<uint32_t>(std::atoi(get(d, PW_KEY_NODE_ID))), get(d, PW_KEY_PORT_NAME), get(d, PW_KEY_AUDIO_CHANNEL),
                       !std::strcmp(get(d, PW_KEY_PORT_DIRECTION), "out"), !std::strcmp(get(d, PW_KEY_PORT_MONITOR), "true")};
    } else {
      return;
    }
    changed();
  }
  void remove(uint32_t id) {
    if (nodes.erase(id) || ports.erase(id)) changed();
  }

  pw_thread_loop* loop_ = nullptr;
  pw_context* ctx_ = nullptr;
  pw_registry* registry_ = nullptr;
  spa_hook coreHook_{}, registryHook_{};
  int pending_ = -1;
  bool answered_ = false, broken_ = false;
};

std::string safeName(std::string s) {
  for (char& c : s)
    if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_')) c = '_';
  return s.empty() ? "KK-Caster" : s;
}

const char* positions(int channels) {
  switch (channels) {
    case 1: return "MONO";
    case 3: return "FL,FR,FC";
    case 4: return "FL,FR,RL,RR";
    case 5: return "FL,FR,FC,RL,RR";
    case 6: return "FL,FR,FC,LFE,RL,RR";
    case 8: return "FL,FR,FC,LFE,RL,RR,SL,SR";
    default: return "FL,FR";
  }
}

// The device, plus the links that feed it. When a stream restarts and its ports come back, they are linked again.
class PipeWireDevice : public Graph, public VirtualDevice {
 public:
  ~PipeWireDevice() override { close(); }
  std::string streamDevice() const override { return device_; }

  bool make(const std::string& name, bool microphone, int channels, const std::string& stream, bool alsoSpeakers, std::string& error) {
    lock();
    for (auto& [id, n] : nodes)
      if (n.name == name) {
        unlock();
        return error = "There already is a sound device called " + name + ". Is Qt-Caster still running?", false;
      }
    if (microphone) {
      create(name, "Audio/Source/Virtual", channels);
      to_ = name;
      if (alsoSpeakers) {
        from_ = stream;  // the stream plays where it normally would, and is linked here as well
      } else {
        from_ = device_ = "kkc." + name;  // the stream plays into a quiet place
        create(from_, "Audio/Sink", channels);
      }
    } else {
      create(name, "Audio/Sink", channels);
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
  void create(const std::string& name, const char* mediaClass, int channels) {
    // The same properties PipeWire's own null sink has, so other programs see no difference.
    pw_properties* p = pw_properties_new(PW_KEY_FACTORY_NAME, "support.null-audio-sink", PW_KEY_NODE_NAME, name.c_str(), PW_KEY_NODE_DESCRIPTION,
                                         name.c_str(), PW_KEY_MEDIA_CLASS, mediaClass, "audio.position", positions(channels),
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
      if (n != nodes.end() && !port.output && n->second.name == to_) in[port.channel] = id, inNode = port.node;
    }
    if (in.empty()) return;
    std::set<std::pair<uint32_t, uint32_t>> now;
    for (auto& [id, port] : ports) {
      auto n = nodes.find(port.node);
      if (n == nodes.end() || !port.output || n->second.name != from_) continue;
      if (n->second.pid && n->second.pid != getpid()) continue;
      auto target = in.find(port.channel);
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

  std::string device_, from_, to_;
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

bool virtualDevicesSupported() { return true; }

std::unique_ptr<VirtualDevice> makeVirtualDevice(const VirtualDeviceWish& w, std::string& error) {
  auto d = std::make_unique<PipeWireDevice>();
  if (!d->ok()) return error = "A virtual device needs PipeWire, and it doesn't answer.", nullptr;
  if (!d->make(safeName(w.name), w.microphone, w.channels, w.stream, w.alsoSpeakers, error)) return nullptr;
  return d;
}

}  // namespace kk

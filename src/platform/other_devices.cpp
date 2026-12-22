// Windows and macOS: the app picks the screen by number, and there are no virtual devices, because
// both systems only allow those through a driver.
#include <gst/gst.h>

#include "platform/platform.h"

namespace kk {
namespace {

class NumberedScreen : public ScreenGrant {
 public:
  ScreenSource open(std::string&) override {
    ScreenSource s;
    if (const char* t = g_getenv("KK_CASTER_TEST_SCREEN"); t && *t) return s;  // a moving test picture, for trying things out
#ifdef _WIN32
    s.type = ScreenSource::Type::Windows;
#else
    s.type = ScreenSource::Type::Mac;
#endif
    return s;
  }
};

// The name an element knows the device by. Each sound system keeps it somewhere else, so the
// element that GStreamer makes for the device is asked.
std::string idOf(GstDevice* d) {
  std::string id;
  GstElement* e = gst_device_create_element(d, nullptr);
  if (!e) return id;
  gst_object_ref_sink(e);
  if (GParamSpec* p = g_object_class_find_property(G_OBJECT_GET_CLASS(e), "device")) {
    GValue v = G_VALUE_INIT;
    g_value_init(&v, p->value_type);
    g_object_get_property(G_OBJECT(e), "device", &v);
    if (G_VALUE_HOLDS_STRING(&v)) {
      if (const char* s = g_value_get_string(&v)) id = s;
    } else if (G_VALUE_HOLDS_INT(&v)) {
      id = std::to_string(g_value_get_int(&v));
    }
    g_value_unset(&v);
  }
  gst_object_unref(e);
  return id;
}

}  // namespace

std::unique_ptr<ScreenRequest> askForScreen(const StreamConfig&, std::function<void(ScreenAnswer)> done, std::function<void()>) {
  ScreenAnswer a;
  a.grant = std::make_unique<NumberedScreen>();
  done(std::move(a));
  return std::make_unique<ScreenRequest>();
}
bool screenChosenByNumber() { return true; }

std::vector<AudioDevice> listAudioDevices(bool inputs) {
  std::vector<AudioDevice> out;
  GstDeviceMonitor* m = gst_device_monitor_new();
  gst_device_monitor_add_filter(m, inputs ? "Audio/Source" : "Audio/Sink", nullptr);
#ifdef _WIN32
  const std::string api = "wasapi2";  // the same devices also show up once per older Windows sound system
#else
  const std::string api;
#endif
  GList* all = gst_device_monitor_get_devices(m);
  for (GList* l = all; l; l = l->next) {
    auto* d = GST_DEVICE(l->data);
    if (!api.empty()) {
      GstStructure* s = gst_device_get_properties(d);
      const char* a = s ? gst_structure_get_string(s, "device.api") : nullptr;
      const bool same = a && api == a;
      if (s) gst_structure_free(s);
      if (!same) continue;
    }
    gchar* label = gst_device_get_display_name(d);
    if (const std::string id = idOf(d); !id.empty()) out.push_back({id, label ? label : id});
    g_free(label);
  }
  g_list_free_full(all, gst_object_unref);
  gst_object_unref(m);
  return out;
}

SoundPick pickOutput(const std::string& chosen) { return {chosen, "", false, ""}; }
bool isOwnDevice(const std::string&) { return false; }

// The system follows its default by itself here; this only finds the name for people.
SoundPick pickInput(const std::string& chosen) {
  SoundPick r{chosen, "", false, ""};
  if (!chosen.empty()) {
    for (auto& d : listAudioDevices(true))
      if (d.id == chosen) r.label = d.label;
    return r;
  }
  GstDeviceMonitor* m = gst_device_monitor_new();
  gst_device_monitor_add_filter(m, "Audio/Source", nullptr);
  GList* all = gst_device_monitor_get_devices(m);
  for (GList* l = all; l; l = l->next) {
    GstStructure* s = gst_device_get_properties(GST_DEVICE(l->data));
    if (!s) continue;
    gboolean isDefault = FALSE, playback = FALSE;
    gst_structure_get_boolean(s, "wasapi2.device.loopback", &playback);
    gst_structure_get_boolean(s, "device.default", &isDefault) || gst_structure_get_boolean(s, "is-default", &isDefault);
    if (isDefault && !playback) {
      gchar* shown = gst_device_get_display_name(GST_DEVICE(l->data));
      const char* actual = gst_structure_get_string(s, "device.actual-name");  // Windows calls the entry itself "Default ..."
      if (actual || r.label.empty()) r.label = actual ? actual : shown ? shown : "";
      g_free(shown);
    }
    gst_structure_free(s);
  }
  g_list_free_full(all, gst_object_unref);
  gst_object_unref(m);
  return r;
}

bool virtualDevicesSupported() { return false; }
std::unique_ptr<VirtualDevice> makeVirtualDevice(const VirtualDeviceWish&, std::string& error) {
  error = "This system can't make virtual sound devices. Turn it off in the stream's settings.";
  return nullptr;
}

}  // namespace kk

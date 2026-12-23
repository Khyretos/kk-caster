// StatusNotifierItem and its menu, spoken directly over D-Bus: works on KDE, Hyprland and sway bars, GNOME with
// its extension, and more, without pulling GTK into the program.
#include <gio/gio.h>
#include <unistd.h>

#include <atomic>
#include <mutex>

#include "core/log.h"
#include "platform/linux_glib.h"
#include "platform/platform.h"
#include "platform/tray.h"

namespace kk {
namespace {

constexpr const char* kWatcher = "org.kde.StatusNotifierWatcher";
constexpr const char* kAppName = "com.kreative_kompas.KKCaster";

const char* kXml = R"xml(<node>
<interface name="org.kde.StatusNotifierItem">
 <property name="Category" type="s" access="read"/><property name="Id" type="s" access="read"/>
 <property name="Title" type="s" access="read"/><property name="Status" type="s" access="read"/>
 <property name="WindowId" type="i" access="read"/><property name="IconName" type="s" access="read"/>
 <property name="IconPixmap" type="a(iiay)" access="read"/><property name="ToolTip" type="(sa(iiay)ss)" access="read"/>
 <property name="ItemIsMenu" type="b" access="read"/><property name="Menu" type="o" access="read"/>
 <method name="Activate"><arg type="i" direction="in"/><arg type="i" direction="in"/></method>
 <method name="SecondaryActivate"><arg type="i" direction="in"/><arg type="i" direction="in"/></method>
 <method name="ContextMenu"><arg type="i" direction="in"/><arg type="i" direction="in"/></method>
 <method name="Scroll"><arg type="i" direction="in"/><arg type="s" direction="in"/></method>
 <signal name="NewIcon"/><signal name="NewToolTip"/>
</interface>
<interface name="com.canonical.dbusmenu">
 <property name="Version" type="u" access="read"/><property name="TextDirection" type="s" access="read"/>
 <property name="Status" type="s" access="read"/><property name="IconThemePath" type="as" access="read"/>
 <method name="GetLayout"><arg type="i" direction="in"/><arg type="i" direction="in"/><arg type="as" direction="in"/>
  <arg type="u" direction="out"/><arg type="(ia{sv}av)" direction="out"/></method>
 <method name="GetGroupProperties"><arg type="ai" direction="in"/><arg type="as" direction="in"/><arg type="a(ia{sv})" direction="out"/></method>
 <method name="GetProperty"><arg type="i" direction="in"/><arg type="s" direction="in"/><arg type="v" direction="out"/></method>
 <method name="Event"><arg type="i" direction="in"/><arg type="s" direction="in"/><arg type="v" direction="in"/><arg type="u" direction="in"/></method>
 <method name="EventGroup"><arg type="a(isvu)" direction="in"/><arg type="ai" direction="out"/></method>
 <method name="AboutToShow"><arg type="i" direction="in"/><arg type="b" direction="out"/></method>
 <method name="AboutToShowGroup"><arg type="ai" direction="in"/><arg type="ai" direction="out"/><arg type="ai" direction="out"/></method>
 <signal name="LayoutUpdated"><arg type="u"/><arg type="i"/></signal>
</interface>
<interface name="org.freedesktop.Application">
 <method name="Activate"><arg type="a{sv}" direction="in"/></method>
</interface></node>)xml";

GDBusNodeInfo* info() {
  static GDBusNodeInfo* n = g_dbus_node_info_new_for_xml(kXml, nullptr);
  return n;
}

// What the D-Bus thread reads and the main thread writes.
struct Shared {
  std::mutex mutex;
  std::vector<TrayItem> menu;
  std::string tooltip;
  std::vector<TrayIcon> icon;
  guint32 revision = 1;
  std::function<void()> clicked;
  std::function<void(int)> chosen;
  std::atomic<bool> shown{false};
  bool listed = false;  // D-Bus thread
  GDBusConnection* bus = nullptr;  // D-Bus thread
  std::string name;
  guint itemReg = 0, menuReg = 0, own = 0, watch = 0, hosts = 0;
};

GVariant* pixmaps(const std::vector<TrayIcon>& icons) {
  GVariantBuilder b;
  g_variant_builder_init(&b, G_VARIANT_TYPE("a(iiay)"));
  for (const auto& i : icons) {
    std::vector<unsigned char> argb(i.rgba.size());
    for (size_t p = 0; p + 3 < argb.size(); p += 4) argb[p] = i.rgba[p + 3], argb[p + 1] = i.rgba[p], argb[p + 2] = i.rgba[p + 1], argb[p + 3] = i.rgba[p + 2];
    g_variant_builder_add(&b, "(ii@ay)", i.size, i.size, g_variant_new_fixed_array(G_VARIANT_TYPE_BYTE, argb.data(), argb.size(), 1));
  }
  return g_variant_builder_end(&b);
}

GVariant* itemProperties(const TrayItem& i) {
  GVariantBuilder b;
  g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
  if (i.id == 0) {
    g_variant_builder_add(&b, "{sv}", "type", g_variant_new_string("separator"));
  } else {
    std::string label;  // an underscore would mark a shortcut letter
    for (char c : i.label) label += c == '_' ? std::string("__") : std::string(1, c);
    g_variant_builder_add(&b, "{sv}", "label", g_variant_new_string(label.c_str()));
  }
  return g_variant_builder_end(&b);
}

// Lines have id 0 for us, but every menu item needs its own number on the bus.
int busId(const TrayItem& i, size_t index) { return i.id ? i.id : 100000 + static_cast<int>(index); }

void menuCall(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar* method, GVariant* args, GDBusMethodInvocation* call, gpointer p) {
  auto* s = static_cast<Shared*>(p);
  const std::string m = method;
  std::lock_guard lock(s->mutex);
  auto clicked = [&](int id, const char* what) {
    if (id > 0 && id < 100000 && std::string(what) == "clicked") post([f = s->chosen, id] { f(id); });
  };
  if (m == "GetLayout") {
    GVariantBuilder kids, root;
    gint32 parent = 0;
    g_variant_get_child(args, 0, "i", &parent);
    g_variant_builder_init(&kids, G_VARIANT_TYPE("av"));
    if (parent == 0)
      for (size_t i = 0; i < s->menu.size(); ++i)
        g_variant_builder_add(&kids, "v", g_variant_new("(i@a{sv}av)", busId(s->menu[i], i), itemProperties(s->menu[i]), nullptr));
    g_variant_builder_init(&root, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&root, "{sv}", "children-display", g_variant_new_string("submenu"));
    g_dbus_method_invocation_return_value(call, g_variant_new("(u(ia{sv}av))", s->revision, parent, &root, &kids));
  } else if (m == "GetGroupProperties") {
    GVariantBuilder out;
    g_variant_builder_init(&out, G_VARIANT_TYPE("a(ia{sv})"));
    for (size_t i = 0; i < s->menu.size(); ++i) g_variant_builder_add(&out, "(i@a{sv})", busId(s->menu[i], i), itemProperties(s->menu[i]));
    g_dbus_method_invocation_return_value(call, g_variant_new("(a(ia{sv}))", &out));
  } else if (m == "GetProperty") {
    gint32 id = 0;
    const gchar* name = nullptr;
    g_variant_get(args, "(i&s)", &id, &name);
    GVariant* v = nullptr;
    for (size_t i = 0; i < s->menu.size() && !v; ++i)
      if (busId(s->menu[i], i) == id) {
        GVariant* d = g_variant_ref_sink(itemProperties(s->menu[i]));
        v = g_variant_lookup_value(d, name, nullptr);
        g_variant_unref(d);
      }
    g_dbus_method_invocation_return_value(call, g_variant_new("(v)", v ? v : g_variant_new_string("")));
    if (v) g_variant_unref(v);
  } else if (m == "Event") {
    gint32 id = 0;
    const gchar* what = nullptr;
    g_variant_get(args, "(i&svu)", &id, &what, nullptr, nullptr);
    clicked(id, what);
    g_dbus_method_invocation_return_value(call, nullptr);
  } else if (m == "EventGroup") {
    GVariantIter* it = nullptr;
    gint32 id = 0;
    const gchar* what = nullptr;
    g_variant_get(args, "(a(isvu))", &it);
    while (g_variant_iter_next(it, "(i&svu)", &id, &what, nullptr, nullptr)) clicked(id, what);
    g_variant_iter_free(it);
    g_dbus_method_invocation_return_value(call, g_variant_new("(ai)", nullptr));
  } else if (m == "AboutToShow") {
    g_dbus_method_invocation_return_value(call, g_variant_new("(b)", FALSE));
  } else {
    g_dbus_method_invocation_return_value(call, g_variant_new("(aiai)", nullptr, nullptr));
  }
}

GVariant* menuProperty(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar* name, GError**, gpointer) {
  const std::string n = name;
  if (n == "Version") return g_variant_new_uint32(3);
  if (n == "IconThemePath") return g_variant_new_strv(nullptr, 0);
  return g_variant_new_string(n == "Status" ? "normal" : "ltr");
}

void itemCall(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar* method, GVariant*, GDBusMethodInvocation* call, gpointer p) {
  auto* s = static_cast<Shared*>(p);
  const std::string m = method;
  if (m == "Activate" || m == "SecondaryActivate") post(s->clicked);
  g_dbus_method_invocation_return_value(call, nullptr);
}

GVariant* itemProperty(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar* name, GError**, gpointer p) {
  auto* s = static_cast<Shared*>(p);
  std::lock_guard lock(s->mutex);
  const std::string n = name;
  if (n == "Category") return g_variant_new_string("ApplicationStatus");
  if (n == "Id") return g_variant_new_string("kk-caster");
  if (n == "Title") return g_variant_new_string("KK Caster");
  if (n == "Status") return g_variant_new_string("Active");
  if (n == "WindowId") return g_variant_new_int32(0);
  if (n == "IconPixmap") return pixmaps(s->icon);
  if (n == "ToolTip") return g_variant_new("(s@a(iiay)ss)", "", pixmaps({}), "KK Caster", s->tooltip.c_str());
  if (n == "ItemIsMenu") return g_variant_new_boolean(FALSE);
  if (n == "Menu") return g_variant_new_object_path("/MenuBar");
  return g_variant_new_string("");  // IconName: empty, so the picture is used
}

const GDBusInterfaceVTable kItem{itemCall, itemProperty, nullptr, {}};
const GDBusInterfaceVTable kMenu{menuCall, menuProperty, nullptr, {}};

// The icon is there when somebody keeps the list of icons and somebody else draws them. Some desktops
// only have the first.
void askShown(Shared* s) {
  g_dbus_connection_call(s->bus, kWatcher, "/StatusNotifierWatcher", "org.freedesktop.DBus.Properties", "Get",
                         g_variant_new("(ss)", kWatcher, "IsStatusNotifierHostRegistered"), G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NONE, 5000, nullptr,
                         [](GObject* o, GAsyncResult* r, gpointer p) {
                           bool drawn = true;  // not every bar answers this
                           if (GVariant* v = g_dbus_connection_call_finish(G_DBUS_CONNECTION(o), r, nullptr)) {
                             GVariant* in = nullptr;
                             g_variant_get(v, "(v)", &in);
                             if (g_variant_is_of_type(in, G_VARIANT_TYPE_BOOLEAN)) drawn = g_variant_get_boolean(in);
                             g_variant_unref(in), g_variant_unref(v);
                           }
                           auto* s = static_cast<Shared*>(p);
                           s->shown = drawn && s->listed;
                           wake();
                         },
                         s);
}

class SniTray : public Tray {
 public:
  SniTray(std::function<void()> clicked, std::function<void(int)> chosen) : s_(std::make_shared<Shared>()) {
    s_->clicked = std::move(clicked);
    s_->chosen = std::move(chosen);
    onGlib([s = s_] {
      s->bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
      if (!s->bus) return;
      s->name = "org.kde.StatusNotifierItem-" + std::to_string(getpid()) + "-1";
      s->itemReg = g_dbus_connection_register_object(s->bus, "/StatusNotifierItem", g_dbus_node_info_lookup_interface(info(), "org.kde.StatusNotifierItem"), &kItem, s.get(), nullptr, nullptr);
      s->menuReg = g_dbus_connection_register_object(s->bus, "/MenuBar", g_dbus_node_info_lookup_interface(info(), "com.canonical.dbusmenu"), &kMenu, s.get(), nullptr, nullptr);
      s->own = g_bus_own_name_on_connection(s->bus, s->name.c_str(), G_BUS_NAME_OWNER_FLAGS_NONE, nullptr, nullptr, nullptr, nullptr);
      // Bars start late and restart; the icon goes along every time one appears.
      s->watch = g_bus_watch_name_on_connection(
          s->bus, kWatcher, G_BUS_NAME_WATCHER_FLAGS_NONE,
          [](GDBusConnection* bus, const gchar*, const gchar*, gpointer p) {
            g_dbus_connection_call(bus, kWatcher, "/StatusNotifierWatcher", kWatcher, "RegisterStatusNotifierItem",
                                   g_variant_new("(s)", static_cast<Shared*>(p)->name.c_str()), nullptr, G_DBUS_CALL_FLAGS_NONE, 5000, nullptr,
                                   [](GObject* o, GAsyncResult* r, gpointer q) {
                                     GVariant* v = g_dbus_connection_call_finish(G_DBUS_CONNECTION(o), r, nullptr);
                                     static_cast<Shared*>(q)->listed = v != nullptr;
                                     if (v) g_variant_unref(v);
                                     askShown(static_cast<Shared*>(q));
                                   },
                                   p);
          },
          [](GDBusConnection*, const gchar*, gpointer p) {
            static_cast<Shared*>(p)->shown = static_cast<Shared*>(p)->listed = false;
            wake();
          },
          s.get(), nullptr);
      s->hosts = g_dbus_connection_signal_subscribe(
          s->bus, kWatcher, kWatcher, nullptr, "/StatusNotifierWatcher", nullptr, G_DBUS_SIGNAL_FLAGS_NONE,
          [](GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar* what, GVariant*, gpointer p) {
            if (g_str_has_prefix(what, "StatusNotifierHost")) askShown(static_cast<Shared*>(p));
          },
          s.get(), nullptr);
    });
  }
  ~SniTray() override {
    onGlib([s = s_] {
      if (!s->bus) return;
      g_bus_unwatch_name(s->watch);
      g_dbus_connection_signal_unsubscribe(s->bus, s->hosts);
      g_bus_unown_name(s->own);
      g_dbus_connection_unregister_object(s->bus, s->itemReg);
      g_dbus_connection_unregister_object(s->bus, s->menuReg);
      g_dbus_connection_flush_sync(s->bus, nullptr, nullptr);
      // `s` itself stays: an answer that is still on its way points at it.
      static std::vector<std::shared_ptr<Shared>> keep;
      keep.push_back(s);
    });
  }
  bool visible() const override { return s_->shown; }

  void update(const std::vector<TrayItem>& menu, const std::string& tooltip, const std::vector<TrayIcon>& icon) override {
    {
      std::lock_guard lock(s_->mutex);
      s_->menu = menu, s_->tooltip = tooltip, s_->icon = icon;
      ++s_->revision;
    }
    onGlib([s = s_] {
      if (!s->bus) return;
      guint32 rev;
      {
        std::lock_guard lock(s->mutex);
        rev = s->revision;
      }
      g_dbus_connection_emit_signal(s->bus, nullptr, "/MenuBar", "com.canonical.dbusmenu", "LayoutUpdated", g_variant_new("(ui)", rev, 0), nullptr);
      for (const char* sig : {"NewIcon", "NewToolTip"})
        g_dbus_connection_emit_signal(s->bus, nullptr, "/StatusNotifierItem", "org.kde.StatusNotifierItem", sig, nullptr, nullptr);
    });
  }

 private:
  std::shared_ptr<Shared> s_;
};

}  // namespace

std::unique_ptr<Tray> makeTray(std::function<void()> clicked, std::function<void(int)> chosen) {
  return std::make_unique<SniTray>(std::move(clicked), std::move(chosen));
}

bool claimSingleInstance(std::function<void()> show) {
  GDBusConnection* bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
  if (!bus) return true;
  static std::function<void()> gShow;
  gShow = std::move(show);
  static const GDBusInterfaceVTable app{[](GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar*, GVariant*, GDBusMethodInvocation* call, gpointer) {
                                          post(gShow);
                                          g_dbus_method_invocation_return_value(call, nullptr);
                                        },
                                        nullptr, nullptr, {}};
  g_dbus_connection_register_object(bus, "/com/kreative_kompas/KKCaster", g_dbus_node_info_lookup_interface(info(), "org.freedesktop.Application"), &app, nullptr, nullptr, nullptr);
  GVariant* v = g_dbus_connection_call_sync(bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "RequestName",
                                            g_variant_new("(su)", kAppName, 4u /* do not queue */), G_VARIANT_TYPE("(u)"), G_DBUS_CALL_FLAGS_NONE, 3000, nullptr, nullptr);
  guint32 answer = 1;
  if (v) {
    g_variant_get(v, "(u)", &answer);
    g_variant_unref(v);
  }
  if (answer != 3) return true;
  v = g_dbus_connection_call_sync(bus, kAppName, "/com/kreative_kompas/KKCaster", "org.freedesktop.Application", "Activate", g_variant_new("(a{sv})", nullptr),
                                  nullptr, G_DBUS_CALL_FLAGS_NONE, 3000, nullptr, nullptr);
  if (v) g_variant_unref(v);
  return false;
}

void notify(const std::string& title, const std::string& text) {
  onGlib([=] {
    GDBusConnection* bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
    if (!bus) return;
    g_dbus_connection_call(bus, "org.freedesktop.Notifications", "/org/freedesktop/Notifications", "org.freedesktop.Notifications", "Notify",
                           g_variant_new("(susssasa{sv}i)", "KK Caster", 0u, "kk-caster", title.c_str(), text.c_str(), nullptr, nullptr, 6000), nullptr,
                           G_DBUS_CALL_FLAGS_NONE, 3000, nullptr, nullptr, nullptr);
    g_object_unref(bus);
  });
}

}  // namespace kk

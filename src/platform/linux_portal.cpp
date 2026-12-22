// Screen permission on Linux, through xdg-desktop-portal (works on every Wayland desktop and most X11 ones).
#include <gio/gio.h>
#include <gio/gunixfdlist.h>
#include <unistd.h>

#include <cstdlib>

#include "core/log.h"
#include "platform/linux_glib.h"
#include "platform/platform.h"

namespace kk {
namespace {

constexpr const char* kService = "org.freedesktop.portal.Desktop";
constexpr const char* kPath = "/org/freedesktop/portal/desktop";
constexpr const char* kCast = "org.freedesktop.portal.ScreenCast";

// Everything here runs on the GLib thread, except where noted.
struct Session : std::enable_shared_from_this<Session> {
  GDBusConnection* bus = nullptr;
  StreamConfig cfg;
  std::function<void(ScreenAnswer)> done;  // main thread
  std::function<void()> closed;            // main thread
  std::string handle, requestPath;
  unsigned node = 0;
  guint responseSub = 0, closedSub = 0;
  std::shared_ptr<bool> alive = std::make_shared<bool>(true);  // main thread: false = nobody listens any more
  int step = 0;

  ~Session() {
    if (!bus) return;
    unsubscribe();
    if (closedSub) g_dbus_connection_signal_unsubscribe(bus, closedSub);
    g_object_unref(bus);
  }
  void unsubscribe() {
    if (responseSub) g_dbus_connection_signal_unsubscribe(bus, responseSub);
    responseSub = 0;
  }

  void finish(ScreenAnswer a) {
    unsubscribe();
    auto shared = std::make_shared<ScreenAnswer>(std::move(a));
    post([alive = alive, done = done, shared] {
      if (*alive) done(std::move(*shared));
    });
  }
  void fail(const std::string& why) {
    logf("screen permission: %s", why.c_str());
    ScreenAnswer a;
    a.error = why;
    finish(std::move(a));
  }

  guint32 property(const char* name) {
    GVariant* v = g_dbus_connection_call_sync(bus, kService, kPath, "org.freedesktop.DBus.Properties", "Get", g_variant_new("(ss)", kCast, name),
                                              G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NONE, 3000, nullptr, nullptr);
    if (!v) return 0;
    GVariant* inner = nullptr;
    g_variant_get(v, "(v)", &inner);
    const guint32 n = g_variant_is_of_type(inner, G_VARIANT_TYPE_UINT32) ? g_variant_get_uint32(inner) : 0;
    g_variant_unref(inner);
    g_variant_unref(v);
    return n;
  }

  // Portal methods answer later with a signal on a path we can work out beforehand.
  std::string expect() {
    static int counter = 0;
    const std::string token = "kk_caster_" + std::to_string(getpid()) + "_" + std::to_string(++counter);
    std::string sender = g_dbus_connection_get_unique_name(bus);
    sender.erase(0, 1);
    for (char& ch : sender)
      if (ch == '.') ch = '_';
    requestPath = std::string(kPath) + "/request/" + sender + "/" + token;
    unsubscribe();
    responseSub = g_dbus_connection_signal_subscribe(
        bus, kService, "org.freedesktop.portal.Request", "Response", requestPath.c_str(), nullptr, G_DBUS_SIGNAL_FLAGS_NONE,
        [](GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar*, GVariant* params, gpointer p) {
          auto self = static_cast<std::weak_ptr<Session>*>(p)->lock();
          if (!self) return;
          guint32 code = 2;
          GVariant* results = nullptr;
          g_variant_get(params, "(u@a{sv})", &code, &results);
          self->answered(code, results);
          g_variant_unref(results);
        },
        new std::weak_ptr<Session>(shared_from_this()), [](gpointer p) { delete static_cast<std::weak_ptr<Session>*>(p); });
    return token;
  }

  void call(const char* method, GVariant* args) {
    g_dbus_connection_call(
        bus, kService, kPath, kCast, method, args, nullptr, G_DBUS_CALL_FLAGS_NONE, -1, nullptr,
        [](GObject* source, GAsyncResult* r, gpointer p) {
          std::unique_ptr<std::weak_ptr<Session>> weak(static_cast<std::weak_ptr<Session>*>(p));
          GError* err = nullptr;
          GVariant* v = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), r, &err);
          if (v) return g_variant_unref(v);
          if (auto self = weak->lock()) {
            logf("screen permission: %s", err->message);
            self->fail("This desktop doesn't offer screen sharing. It needs xdg-desktop-portal.");
          }
          g_error_free(err);
        },
        new std::weak_ptr<Session>(shared_from_this()));
  }

  void begin() {
    GError* err = nullptr;
    bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, &err);
    if (!bus) {
      const std::string why = err->message;
      g_error_free(err);
      logf("no session bus: %s", why.c_str());
      return fail("This desktop doesn't offer screen sharing. It needs xdg-desktop-portal.");
    }
    const std::string token = expect();
    GVariantBuilder o;
    g_variant_builder_init(&o, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&o, "{sv}", "handle_token", g_variant_new_string(token.c_str()));
    g_variant_builder_add(&o, "{sv}", "session_handle_token", g_variant_new_string((token + "_s").c_str()));
    call("CreateSession", g_variant_new("(a{sv})", &o));
  }

  void selectSources() {
    const guint32 version = property("version"), types = property("AvailableSourceTypes"), cursors = property("AvailableCursorModes");
    const std::string token = expect();
    GVariantBuilder o;
    g_variant_builder_init(&o, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&o, "{sv}", "handle_token", g_variant_new_string(token.c_str()));
    g_variant_builder_add(&o, "{sv}", "types", g_variant_new_uint32(types & 3 ? types & 3 : 1));  // screens and windows
    const guint32 cursor = cfg.showCursor ? 2 : 1;                                              // in the picture, or hidden
    if (version >= 2 && (cursors & cursor)) g_variant_builder_add(&o, "{sv}", "cursor_mode", g_variant_new_uint32(cursor));
    if (version >= 4) {
      g_variant_builder_add(&o, "{sv}", "persist_mode", g_variant_new_uint32(2));  // until the person takes it back
      if (!cfg.restoreToken.empty()) g_variant_builder_add(&o, "{sv}", "restore_token", g_variant_new_string(cfg.restoreToken.c_str()));
    }
    call("SelectSources", g_variant_new("(oa{sv})", handle.c_str(), &o));
  }

  void startCast() {
    const std::string token = expect();
    GVariantBuilder o;
    g_variant_builder_init(&o, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&o, "{sv}", "handle_token", g_variant_new_string(token.c_str()));
    call("Start", g_variant_new("(osa{sv})", handle.c_str(), "", &o));
  }

  void answered(guint32 code, GVariant* results);

  // Any thread.
  void close() {
    onGlib([self = shared_from_this()] {
      if (self->bus && !self->handle.empty())
        g_dbus_connection_call(self->bus, kService, self->handle.c_str(), "org.freedesktop.portal.Session", "Close", nullptr, nullptr,
                               G_DBUS_CALL_FLAGS_NONE, -1, nullptr, nullptr, nullptr);
      else if (self->bus && !self->requestPath.empty())
        g_dbus_connection_call(self->bus, kService, self->requestPath.c_str(), "org.freedesktop.portal.Request", "Close", nullptr, nullptr,
                               G_DBUS_CALL_FLAGS_NONE, -1, nullptr, nullptr, nullptr);
      self->unsubscribe();
      if (self->closedSub) g_dbus_connection_signal_unsubscribe(self->bus, self->closedSub);
      self->closedSub = 0;
      self->handle.clear();
    });
  }
};

class PortalGrant : public ScreenGrant {
 public:
  explicit PortalGrant(std::shared_ptr<Session> s) : s_(std::move(s)) {}
  ~PortalGrant() override {
    *s_->alive = false;
    if (fd_ >= 0) ::close(fd_);
    s_->close();
  }
  ScreenSource open(std::string& error) override {
    ScreenSource src;
    src.type = ScreenSource::Type::PipeWire;
    src.node = s_->node;
    if (fd_ >= 0) ::close(fd_);
    fd_ = -1;
    GVariantBuilder o;
    g_variant_builder_init(&o, G_VARIANT_TYPE_VARDICT);
    GUnixFDList* fds = nullptr;
    GError* err = nullptr;
    GVariant* v = g_dbus_connection_call_with_unix_fd_list_sync(s_->bus, kService, kPath, kCast, "OpenPipeWireRemote",
                                                                g_variant_new("(oa{sv})", s_->handle.c_str(), &o), G_VARIANT_TYPE("(h)"),
                                                                G_DBUS_CALL_FLAGS_NONE, 5000, nullptr, &fds, nullptr, &err);
    if (!v) {
      logf("OpenPipeWireRemote: %s", err->message);
      g_error_free(err);
      error = "The desktop took back the permission to record the screen.";
      return src;
    }
    gint32 index = 0;
    g_variant_get(v, "(h)", &index);
    fd_ = g_unix_fd_list_get(fds, index, nullptr);
    g_variant_unref(v);
    g_object_unref(fds);
    src.fd = fd_;  // the pipeline makes its own copy
    return src;
  }

 private:
  std::shared_ptr<Session> s_;
  int fd_ = -1;
};

void Session::answered(guint32 code, GVariant* results) {
  if (code != 0) {
    if (code == 1) return finish({});  // the person said no
    // A saved permission that no longer fits: ask again, without it.
    if (!cfg.restoreToken.empty() && step == 1) {
      cfg.restoreToken.clear();
      return selectSources();
    }
    return fail("The desktop couldn't share the screen.");
  }
  switch (step++) {
    case 0: {
      const gchar* h = nullptr;
      if (!g_variant_lookup(results, "session_handle", "&s", &h) && !g_variant_lookup(results, "session_handle", "&o", &h))
        return fail("The desktop couldn't share the screen.");
      handle = h;
      closedSub = g_dbus_connection_signal_subscribe(
          bus, kService, "org.freedesktop.portal.Session", "Closed", handle.c_str(), nullptr, G_DBUS_SIGNAL_FLAGS_NONE,
          [](GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar*, GVariant*, gpointer p) {
            if (auto self = static_cast<std::weak_ptr<Session>*>(p)->lock())
              post([alive = self->alive, closed = self->closed] {
                if (*alive) closed();
              });
          },
          new std::weak_ptr<Session>(shared_from_this()), [](gpointer p) { delete static_cast<std::weak_ptr<Session>*>(p); });
      return selectSources();
    }
    case 1: return startCast();
    default: {
      GVariant* streams = g_variant_lookup_value(results, "streams", G_VARIANT_TYPE("a(ua{sv})"));
      if (!streams || g_variant_n_children(streams) == 0) {
        if (streams) g_variant_unref(streams);
        return fail("The desktop shared nothing.");
      }
      GVariant* props = nullptr;
      g_variant_get_child(streams, 0, "(u@a{sv})", &node, &props);
      g_variant_unref(props);
      g_variant_unref(streams);
      ScreenAnswer a;
      const gchar* token = nullptr;
      if (g_variant_lookup(results, "restore_token", "&s", &token)) a.restoreToken = token;
      a.grant = std::make_unique<PortalGrant>(shared_from_this());
      return finish(std::move(a));
    }
  }
}

class PortalRequest : public ScreenRequest {
 public:
  explicit PortalRequest(std::shared_ptr<Session> s) : s_(std::move(s)) {}
  ~PortalRequest() override {
    if (answered) return;  // from here the grant owns the session
    *s_->alive = false;
    s_->close();
  }
  std::shared_ptr<Session> s_;
  bool answered = false;
};

class X11Grant : public ScreenGrant {
  ScreenSource open(std::string&) override {
    ScreenSource s;
    s.type = ScreenSource::Type::X11;
    return s;
  }
};

class TestGrant : public ScreenGrant {
  ScreenSource open(std::string&) override { return {}; }
};

}  // namespace

bool screenChosenByNumber() { return false; }

std::unique_ptr<ScreenRequest> askForScreen(const StreamConfig& c, std::function<void(ScreenAnswer)> done, std::function<void()> closed) {
  auto s = std::make_shared<Session>();
  auto request = std::make_unique<PortalRequest>(s);
  s->cfg = c;
  s->closed = std::move(closed);
  // The request may be moved or destroyed by `done`, so mark it first.
  s->done = [r = request.get(), done = std::move(done), x11 = !g_getenv("WAYLAND_DISPLAY") && g_getenv("DISPLAY")](ScreenAnswer a) {
    r->answered = true;
    if (!a.error.empty() && x11) {  // older X11 desktops have no portal for this
      a.error.clear();
      a.grant = std::make_unique<X11Grant>();
    }
    done(std::move(a));
  };
  if (const char* t = g_getenv("KK_CASTER_TEST_SCREEN"); c.madeUp || (t && *t)) {  // a moving test picture, for trying things out
    ScreenAnswer a;
    a.grant = std::make_unique<TestGrant>();
    s->finish(std::move(a));
  } else {
    onGlib([s] { s->begin(); });
  }
  return request;
}

}  // namespace kk

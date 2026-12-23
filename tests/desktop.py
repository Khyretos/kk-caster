"""Stands in for the parts of a desktop that KK Caster talks to: the bar with tray icons, messages,
and the question which screen to share. Start it inside tests/session.sh."""
import os
import socket
import subprocess
import threading
import time

from gi.repository import Gio, GLib

XML = """<node>
<interface name="org.kde.StatusNotifierWatcher"><method name="RegisterStatusNotifierItem"><arg type="s" direction="in"/></method>
 <signal name="StatusNotifierHostRegistered"/><property name="IsStatusNotifierHostRegistered" type="b" access="read"/></interface>
<interface name="org.freedesktop.Notifications"><method name="Notify">
 <arg type="s" direction="in"/><arg type="u" direction="in"/><arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="s" direction="in"/>
 <arg type="as" direction="in"/><arg type="a{sv}" direction="in"/><arg type="i" direction="in"/><arg type="u" direction="out"/></method></interface>
<interface name="org.freedesktop.portal.ScreenCast">
 <method name="CreateSession"><arg type="a{sv}" direction="in"/><arg type="o" direction="out"/></method>
 <method name="SelectSources"><arg type="o" direction="in"/><arg type="a{sv}" direction="in"/><arg type="o" direction="out"/></method>
 <method name="Start"><arg type="o" direction="in"/><arg type="s" direction="in"/><arg type="a{sv}" direction="in"/><arg type="o" direction="out"/></method>
 <method name="OpenPipeWireRemote"><arg type="o" direction="in"/><arg type="a{sv}" direction="in"/><arg type="h" direction="out"/></method>
 <property name="version" type="u" access="read"/><property name="AvailableSourceTypes" type="u" access="read"/>
 <property name="AvailableCursorModes" type="u" access="read"/></interface>
<interface name="org.freedesktop.portal.Session"><method name="Close"/><signal name="Closed"/></interface>
</node>"""
PORTAL = "/org/freedesktop/portal/desktop"


class Desktop:
    def __init__(self):
        self.calls = []  # (method, arguments), in order
        self.answer = {}  # method: the code the portal answers with; 0 is yes, 1 the person said no
        self.item = None  # the bus name of the tray icon
        self.node = 0  # the PipeWire node of the made-up screen
        self.sessions = []
        self.owned = {}
        self.draws = True  # does something draw the icons that the bar keeps a list of?
        self.bus = Gio.DBusConnection.new_for_address_sync(
            os.environ["DBUS_SESSION_BUS_ADDRESS"],
            Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT | Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION, None, None)
        self.info = Gio.DBusNodeInfo.new_for_xml(XML)
        for path, name in (("/StatusNotifierWatcher", "org.kde.StatusNotifierWatcher"), ("/org/freedesktop/Notifications", "org.freedesktop.Notifications"),
                           (PORTAL, "org.freedesktop.portal.ScreenCast")):
            self.bus.register_object(path, self.info.lookup_interface(name), self.call, self.get, None)
        threading.Thread(target=GLib.MainLoop().run, daemon=True).start()
        self.own("org.freedesktop.Notifications", "org.freedesktop.portal.Desktop")

    def own(self, *names):
        for name in names:
            self.owned[name] = Gio.bus_own_name_on_connection(self.bus, name, Gio.BusNameOwnerFlags.NONE, None, None)

    def show_bar(self):  # bars often start later than programs
        self.own("org.kde.StatusNotifierWatcher")

    def end_bar(self):
        Gio.bus_unown_name(self.owned.pop("org.kde.StatusNotifierWatcher"))

    def draw_icons(self):
        self.draws = True
        self.bus.emit_signal(None, "/StatusNotifierWatcher", "org.kde.StatusNotifierWatcher", "StatusNotifierHostRegistered", None)

    def click(self):  # on the icon itself
        self.ask("/StatusNotifierItem", "org.kde.StatusNotifierItem", "Activate", GLib.Variant("(ii)", (0, 0)))

    def start_screen(self, width=1280, height=720, pixels_too=False):
        """A made-up screen: a PipeWire node that moves. Most desktops say nothing about the shape of a pixel, pixels_too does."""
        # These tools belong to the system, so they must not get the libraries under test
        ours = ("LD_LIBRARY_PATH", "SPA_PLUGIN_DIR", "PIPEWIRE_MODULE_DIR", "PIPEWIRE_CONFIG_DIR")
        system = {k: v for k, v in os.environ.items() if k not in ours and not k.startswith("GST_")}
        picture = "video/x-raw,format=BGRx,width=%d,height=%d,framerate=30/1" % (width, height) + (",pixel-aspect-ratio=1/1" if pixels_too else "")
        self.screen = subprocess.Popen(
            ["/usr/bin/gst-launch-1.0", "-q", "videotestsrc", "is-live=true", "!", picture, "!",
             "capssetter", "replace=true", "caps=" + picture, "!",
             "pipewiresink", "mode=provide", "stream-properties=props,node.name=KKFakeScreen,media.class=Video/Source"], env=system)
        for _ in range(50):
            out = subprocess.run(["/usr/bin/pw-cli", "ls", "Node"], capture_output=True, text=True, env=system).stdout
            number = 0
            for line in out.splitlines():
                if line.strip().startswith("id "):
                    number = int(line.split()[1].strip(","))
                if "KKFakeScreen" in line:
                    self.node = number
                    return
            time.sleep(0.2)
        raise RuntimeError("the made-up screen didn't start")

    # What the person does in the menu of the tray icon
    def ask(self, path, interface, method, args=None):
        return self.bus.call_sync(self.item, path, interface, method, args, None, 0, 5000, None).unpack()

    def menu(self):
        """{label: id} of the menu."""
        _, (_, _, kids) = self.ask("/MenuBar", "com.canonical.dbusmenu", "GetLayout", GLib.Variant("(iias)", (0, -1, [])))
        return {props["label"]: number for number, props, _ in kids if "label" in props}

    def choose(self, label, seconds=10):
        end = time.time() + seconds  # the menu changes a moment after the stream
        while label not in self.menu() and time.time() < end:
            time.sleep(0.1)
        self.ask("/MenuBar", "com.canonical.dbusmenu", "Event", GLib.Variant("(isvu)", (self.menu()[label], "clicked", GLib.Variant("s", ""), 0)))

    def property(self, interface, name):
        path = "/MenuBar" if "dbusmenu" in interface else "/StatusNotifierItem"
        return self.ask(path, "org.freedesktop.DBus.Properties", "Get", GLib.Variant("(ss)", (interface, name)))[0]

    def tooltip(self):
        return self.property("org.kde.StatusNotifierItem", "ToolTip")[3].split("\n")[0]

    def stop_sharing(self):  # the button most desktops show while a screen is shared
        self.bus.emit_signal(None, self.sessions[-1], "org.freedesktop.portal.Session", "Closed", None)

    # ---- What the program asks ------------------------------------------------------
    def respond(self, sender, options, method, results):
        code = self.answer.get(method, 0)
        if isinstance(code, list):
            code = code.pop(0) if code else 0
        path = "%s/request/%s/%s" % (PORTAL, sender[1:].replace(".", "_"), options["handle_token"])
        body = GLib.Variant("(ua{sv})", (code, {} if code else results))
        GLib.timeout_add(20, lambda: self.bus.emit_signal(sender, path, "org.freedesktop.portal.Request", "Response", body) and False)
        return GLib.Variant("(o)", (path,))

    def call(self, bus, sender, path, interface, method, args, invocation):
        a = args.unpack()
        self.calls.append((method, a))
        if self.answer.get(method) == "error":
            return invocation.return_dbus_error("org.freedesktop.portal.Error.Failed", "no")
        if method == "RegisterStatusNotifierItem":
            self.item = a[0]
            invocation.return_value(None)
        elif method == "Notify":
            invocation.return_value(GLib.Variant("(u)", (1,)))
        elif method == "CreateSession":
            self.sessions.append("%s/session/x/%s" % (PORTAL, a[0]["session_handle_token"]))
            bus.register_object(self.sessions[-1], self.info.lookup_interface("org.freedesktop.portal.Session"), self.call, None, None)
            invocation.return_value(self.respond(sender, a[0], method, {"session_handle": GLib.Variant("s", self.sessions[-1])}))
        elif method == "SelectSources":
            invocation.return_value(self.respond(sender, a[1], method, {}))
        elif method == "Start":
            invocation.return_value(self.respond(sender, a[2], method, {"streams": GLib.Variant("a(ua{sv})", [(self.node, {})]), "restore_token": GLib.Variant("s", "token-1")}))
        elif method == "OpenPipeWireRemote":
            s = socket.socket(socket.AF_UNIX)
            s.connect(os.environ["XDG_RUNTIME_DIR"] + "/pipewire-0")
            fds = Gio.UnixFDList.new()
            index = fds.append(s.fileno())
            invocation.return_value_with_unix_fd_list(GLib.Variant("(h)", (index,)), fds)
        else:
            invocation.return_value(None)

    def get(self, bus, sender, path, interface, name):
        if name == "IsStatusNotifierHostRegistered":
            return GLib.Variant("b", self.draws)
        return GLib.Variant("u", {"version": 5, "AvailableSourceTypes": 3, "AvailableCursorModes": 7}[name])

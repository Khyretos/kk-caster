#!/usr/bin/env python3
"""Runs the real program, with a stand-in for the desktop around it (see desktop.py).
   tests/session.sh tests/program_test.py build/kk-caster [name of one test]"""
import atexit
import json
import os
import re
import signal
import subprocess
import sys
import tempfile
import threading
import time

from desktop import Desktop

PROGRAM = os.path.abspath(sys.argv[1])
BUILD_SERVER = "CI" in os.environ  # it can be too busy for every picture, so there it is enough that they arrive
desk = Desktop()
failures = 0


def check(ok, what):
    global failures
    print("ok  " if ok else "FAIL", what, flush=True)
    failures += not ok


def wait(f, seconds=30):  # a build server can be busy
    end = time.time() + seconds
    while time.time() < end:
        try:
            if f():
                return True
        except Exception:
            pass
        time.sleep(0.1)
    return False


class Program:
    def __init__(self, streams=None, folder=None, options=(), **env):
        self.folder = folder or tempfile.mkdtemp(prefix="kk-program-")
        if streams is not None:
            with open(self.folder + "/streams.json", "w") as f:
                json.dump({"version": 1, "settings": {}, "streams": streams}, f)
        self.env = {**os.environ, "KK_CASTER_CONFIG_DIR": self.folder, "SDL_VIDEO_DRIVER": "dummy", "SDL_RENDER_DRIVER": "software", **env}
        desk.item = None
        desk.calls.clear()
        self.log = open(self.folder + "/output", "a+")
        self.p = subprocess.Popen([PROGRAM, *options], env=self.env, stdout=self.log, stderr=self.log)
        atexit.register(self.p.kill)  # a test that breaks off must not leave it running for the next one

    def said(self, text):
        with open(self.folder + "/output") as f:
            return text in f.read()

    def ready(self):
        return wait(lambda: desk.item and desk.menu())

    def end(self, sig=signal.SIGTERM):
        self.p.send_signal(sig)
        return self.p.wait(30)

    def saved(self):
        with open(self.folder + "/streams.json") as f:
            return json.load(f)["streams"]


def screen(**more):
    return {"id": "s", "kind": "send-screen", "name": "Screen", "host": "127.0.0.1", "port": 5810, "width": 640, "height": 360, "fps": 30, "encoder": "x264", "autoStart": True, **more}


def tray():
    a = Program([{"id": "a", "kind": "receive-screen", "name": "In_one", "port": 5800}], options=["--hidden"])
    time.sleep(1)
    desk.show_bar()
    check(a.ready(), "the icon comes into a bar that starts later")
    check(list(desk.menu()) == ["Open KK Caster", "Send a screen", "Send sound", "Receive a screen", "Receive sound", "Start In__one", "Quit"], "the menu has every stream")
    icons = desk.property("org.kde.StatusNotifierItem", "IconPixmap")
    check(sorted(i[0] for i in icons) == [16, 22, 24, 32, 48, 64] and all(len(i[2]) == i[0] * i[1] * 4 for i in icons), "the picture is there in every size")
    before = icons
    check(desk.tooltip() == "Nothing is streaming", "nothing starts by itself")
    for name, value in {"Category": "ApplicationStatus", "Id": "kk-caster", "Title": "KK Caster", "Status": "Active", "WindowId": 0, "ItemIsMenu": False, "Menu": "/MenuBar", "IconName": ""}.items():
        check(desk.property("org.kde.StatusNotifierItem", name) == value, "the bar can read " + name)
    for name, value in {"Version": 3, "TextDirection": "ltr", "Status": "normal", "IconThemePath": []}.items():
        check(desk.property("com.canonical.dbusmenu", name) == value, "the menu can read " + name)
    v = desk_variant
    menu = "com.canonical.dbusmenu"
    first = desk.menu()["Start In__one"]
    check(len(desk.ask("/MenuBar", menu, "GetGroupProperties", v("(aias)", ([], [])))[0]) == 10, "bars that ask for all items at once")
    check(desk.ask("/MenuBar", menu, "GetProperty", v("(is)", (first, "label"))) == ("Start In__one",), "bars that ask for one item")
    check(desk.ask("/MenuBar", menu, "AboutToShow", v("(i)", (0,))) == (False,), "opening the menu")
    check(desk.ask("/MenuBar", menu, "AboutToShowGroup", v("(ai)", ([0],))) == ([], []), "opening menus together")
    desk.ask("/MenuBar", menu, "EventGroup", v("(a(isvu))", ([(first, "clicked", v("s", ""), 0)],)))
    check(wait(lambda: "Stop In__one" in desk.menu()), "a stream starts from the menu")
    sender = subprocess.Popen([PROGRAM, "--test", "send", "screen", "--to", "127.0.0.1", "--port", "5800", "--seconds", "60", "--encoder", "x264"], env=a.env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    check(wait(lambda: a.said("In_one: live")), "it receives")
    check(wait(lambda: desk.property("org.kde.StatusNotifierItem", "IconPixmap") != before), "the icon shows that something is live")
    sender.terminate()
    sender.wait(30)
    desk.choose("Stop In__one")
    check(wait(lambda: "Start In__one" in desk.menu()), "and stops from the menu")
    desk.ask("/StatusNotifierItem", "org.kde.StatusNotifierItem", "Activate", v("(ii)", (0, 0)))

    again = subprocess.run([PROGRAM], env=a.env, capture_output=True, text=True, timeout=60)
    check(again.returncode == 0 and "already running" in again.stdout, "a second start opens the first one")
    desk.choose("Quit")
    check(a.p.wait(30) == 0, "quit from the menu")


def hiding():
    """The menu tells whether the window is there: only then it offers to hide it."""
    def there():
        return "Hide window" in desk.menu()

    def hidden():
        return "Hide window" not in desk.menu()

    desk.show_bar()
    a = Program([{"id": "a", "kind": "receive-screen", "name": "In", "port": 5840, "autoStart": True}])
    check(a.ready() and wait(there), "the window opens")
    desk.choose("Hide window")
    check(wait(hidden) and "Stop In" in desk.menu(), "it hides, and the stream goes on")
    desk.click()
    check(wait(there), "a click on the icon brings it back")
    desk.choose("Hide window")
    wait(hidden)
    desk.choose("Open KK Caster")
    check(wait(there), "so does the menu")
    desk.choose("Hide window")
    wait(hidden)
    subprocess.run([PROGRAM], env=a.env, stdout=subprocess.DEVNULL, timeout=60)
    check(wait(there), "and starting it again")
    desk.choose("Hide window")
    wait(hidden)
    desk.choose("Send a screen")
    check(wait(there), "and a new stream from the menu")

    desk.choose("Hide window")
    wait(hidden)
    desk.end_bar()
    time.sleep(3)
    check(hidden(), "a bar that restarts changes nothing")
    check(wait(there), "without an icon the window comes back by itself")
    desk.draws = False
    desk.show_bar()
    time.sleep(1)
    desk.choose("Hide window")
    time.sleep(1)
    check(there(), "it doesn't hide when nobody draws the icon")
    desk.draw_icons()
    time.sleep(1)
    desk.choose("Hide window")
    check(wait(hidden), "and it does once somebody does")
    check(a.end() == 0, "a normal end")


def permission():
    desk.show_bar()
    desk.start_screen()
    a = Program([screen()])
    check(a.ready() and wait(lambda: desk.tooltip() == "1 stream is live"), "a shared screen goes live")
    asked = dict(desk.calls)
    check(asked["SelectSources"][1]["types"] == 3 and asked["SelectSources"][1]["persist_mode"] == 2 and "restore_token" not in asked["SelectSources"][1], "it asks for screens and windows")
    check(asked["SelectSources"][1]["cursor_mode"] == 2, "with the mouse pointer")
    check(wait(lambda: a.saved()[0].get("restoreToken") == "token-1"), "the permission is kept")
    desk.stop_sharing()
    check(wait(lambda: desk.tooltip() == "Nothing is streaming"), "stopping from the desktop stops the stream")
    desk.calls.clear()
    desk.choose("Start Screen")
    check(wait(lambda: desk.tooltip() == "1 stream is live") and dict(desk.calls)["SelectSources"][1]["restore_token"] == "token-1", "the next time it uses the permission")
    desk.choose("Stop Screen")
    check(wait(lambda: any(m == "Close" for m, _ in desk.calls)), "the desktop hears that sharing ended")

    desk.answer = {"SelectSources": [2]}  # the old permission no longer fits
    desk.choose("Start Screen")
    check(wait(lambda: desk.tooltip() == "1 stream is live"), "an old permission: it asks again")
    desk.choose("Stop Screen")
    for answer, message, what in (({"Start": 1}, "No screen was chosen", "saying no"), ({"Start": 2}, "couldn't share the screen", "a desktop that fails"),
                                  ({"CreateSession": "error"}, "doesn't offer screen sharing", "a desktop without screen sharing"),
                                  ({"OpenPipeWireRemote": "error"}, "took back the permission", "a permission taken back")):
        wait(lambda: "Start Screen" in desk.menu())
        desk.answer = answer
        desk.choose("Start Screen")
        check(wait(lambda: a.said(message)), what + " is said plainly")
        try:
            desk.choose("Stop Screen", 1)
        except KeyError:  # it stopped by itself
            pass
    desk.answer = {}
    desk.screen.kill()
    check(a.end() == 0, "a normal end")


def arriving(port):
    """The size of the picture that arrives on a port."""
    p = subprocess.Popen(["gst-launch-1.0", "-v", "udpsrc", "port=%d" % port, "caps=application/x-rtp,media=video,clock-rate=90000,encoding-name=H264", "!",
                          "rtph264depay", "!", "h264parse", "!", "fakesink", "name=end"], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
    stop = threading.Timer(30, p.kill)
    stop.start()
    size = None
    for line in p.stdout:
        size = re.search(r"width=\(int\)(\d+), height=\(int\)(\d+)", line)
        if size:
            break
    stop.cancel()
    p.kill()
    return size and tuple(int(n) for n in size.groups())


def original():
    desk.show_bar()
    for width, height in ((1920, 1080), (1366, 767), (1003, 777)):  # a whole screen, and windows
        for encoder in ("x264", "auto"):
            desk.start_screen(width, height, pixels_too=encoder == "auto")
            a = Program([screen(width=0, height=0, encoder=encoder)])
            what = "%dx%d in its original size, encoder %s" % (width, height, encoder)
            check(a.ready() and wait(lambda: desk.tooltip() == "1 stream is live") and not a.said("error"), what)
            size = arriving(5810)
            # The encoders only take even sizes, and the picture keeps its shape
            check(size and all(n % 2 == 0 and 0 <= want - n <= 3 for n, want in zip(size, (width, height))), "and that is the size that arrives: %s" % (size,))
            check(a.end() == 0, "a normal end")
            desk.screen.kill()
            desk.screen.wait()


def crash():
    desk.show_bar()
    a = Program([{"id": "a", "kind": "receive-screen", "name": "In", "port": 5820, "autoStart": True}])
    check(a.ready() and wait(lambda: "Stop In" in desk.menu()), "it starts by itself")
    check(a.end(signal.SIGSEGV) == -signal.SIGSEGV, "a crash is still a crash for the system")
    b = Program(folder=a.folder, options=["--hidden"])
    check(b.ready() and wait(lambda: "Start In" in desk.menu()) and b.said("crashed last time"), "after a crash nothing starts by itself")
    check(b.end() == 0, "a normal end")
    c = Program(folder=a.folder)
    check(c.ready() and wait(lambda: "Stop In" in desk.menu()), "and the time after that it does")
    check(c.end(signal.SIGINT) == 0, "Ctrl+C is a normal end")


def options():
    def run(*args, **env):
        return subprocess.run([PROGRAM, *args], capture_output=True, text=True, timeout=60, env={**os.environ, "KK_CASTER_CONFIG_DIR": folder, **env})
    folder = tempfile.mkdtemp(prefix="kk-program-")
    check(run("--version").stdout.startswith("KK Caster "), "--version")
    check("--hidden" in run("--help").stdout and "--test" in run("--help").stdout, "--help")
    r = run(SDL_VIDEO_DRIVER="nonsense")
    check(r.returncode == 1 and "can't open a window" in r.stderr, "without a screen it says so")
    check(run("--test", "send", "nonsense").returncode == 2, "a test that doesn't exist")
    check(run("--test", "send", "screen").returncode == 2, "a test without an address")
    r = run("--test", "receive", "screen", "--port", "5830", "--wait", "1")
    check(r.returncode == 1 and json.loads(r.stdout)["problem"] == "Nothing came in.", "a test in which nothing arrives")
    for kind, extra in (("screen", ["--size", "640x360", "--fps", "30", "--encoder", "x264"]), ("sound", ["--codec", "aac"])):
        report = folder + "/report.json"
        codec = extra if kind == "sound" else []
        receiver = subprocess.Popen([PROGRAM, "--test", "receive", kind, "--port", "5831", "--seconds", "3", "--report", report, *codec],
                                    env={**os.environ, "KK_CASTER_CONFIG_DIR": folder}, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        s = run("--test", "send", kind, "--to", "127.0.0.1", "--port", "5831", "--seconds", "6", *extra)
        check(s.returncode == 0 and receiver.wait(60) == 0, "the test mode works for " + kind)
        with open(report) as f:
            r = json.load(f)
        check(r["works"] and r["live_seconds"] >= 3 and r["lost_packets"] == 0 and (r["fps"] > (0 if BUILD_SERVER else 25) if kind == "screen" else r["loudest"] > 0.3), "and measures: " + json.dumps(r))


from gi.repository import GLib  # noqa: E402

desk_variant = GLib.Variant
tests = {"tray": tray, "hiding": hiding, "permission": permission, "original": original, "crash": crash, "options": options}
for name in sys.argv[2:] or tests:
    tests[name]()
print(f"{failures} failed" if failures else "all passed")
sys.exit(failures != 0)

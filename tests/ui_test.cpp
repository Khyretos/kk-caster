// Uses the real window code the way a person does: moves the mouse, clicks, types. The window is
// drawn in memory, so no screen is needed. What must come out is checked in the saved settings, in
// what the tray is told, and in the pixels.
#include <SDL3/SDL.h>
#include <gst/gst.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "imgui.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlrenderer3.h"
#include "imgui_internal.h"
#include "ui/app.h"
#include "ui/theme.h"

using namespace kk;

namespace {

int failures = 0;
#define CHECK(x) \
  do { \
    if (!(x)) { \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
      ++failures; \
    } \
  } while (0)

// ---- What ImGui drew last, by the name in the code ------------------------------------
std::map<ImGuiID, ImRect> gRects, gNewRects;
std::multimap<std::string, ImGuiID> gNames, gNewNames;

}  // namespace

// ImGui calls these in a build with IMGUI_ENABLE_TEST_ENGINE. The app itself is built without.
void ImGuiTestEngineHook_ItemAdd(ImGuiContext*, ImGuiID id, const ImRect& bb, const ImGuiLastItemData*) {
  if (id) gNewRects[id] = bb;
}
void ImGuiTestEngineHook_ItemInfo(ImGuiContext*, ImGuiID id, const char* label, ImGuiItemStatusFlags) {
  if (id && label) gNewNames.emplace(label, id);
}
void ImGuiTestEngineHook_Log(ImGuiContext*, const char*, ...) {}
const char* ImGuiTestEngine_FindItemDebugLabel(ImGuiContext*, ImGuiID) { return nullptr; }

namespace {

struct FakeTray : Tray {
  inline static std::vector<TrayItem> menu;
  inline static std::string tip, all;  // the first line, and everything
  inline static size_t pixels;
  inline static bool there = true;
  static std::string label(int id) {
    for (auto& i : menu)
      if (i.id == id) return i.label;
    return {};
  }
  bool visible() const override { return there; }
  void update(const std::vector<TrayItem>& m, const std::string& t, const std::vector<TrayIcon>& i) override {
    menu = m, all = t, tip = all.substr(0, all.find('\n')), pixels = i.empty() ? 0 : i[0].rgba.size();
  }
};

// One window with the app in it.
class Desk {
 public:
  explicit Desk(Store store, std::string note = {}, int w = 1100, int h = 1300) {
    gchar* d = g_dir_make_tmp("kk-ui-XXXXXX", nullptr);
    dir = d;
    g_free(d);
    window_ = SDL_CreateWindow("test", w, h, 0);
    renderer_ = SDL_CreateRenderer(window_, "software");
    ImGui::CreateContext();
    ImGui_ImplSDL3_InitForSDLRenderer(window_, renderer_);
    ImGui_ImplSDLRenderer3_Init(renderer_);
    ImGui::GetCurrentContext()->TestEngineHookItems = true;
    app = std::make_unique<ui::App>(window_, renderer_, dir, std::move(store), note);
    TrayIcon icon{16, std::vector<unsigned char>(16 * 16 * 4, 90)};
    app->attachTray(std::make_unique<FakeTray>(), {icon});
    app->setShown(true);
    SDL_Event e{};
    e.type = SDL_EVENT_WINDOW_FOCUS_GAINED, e.window.windowID = SDL_GetWindowID(window_);
    ImGui_ImplSDL3_ProcessEvent(&e);
    frame(3);
  }
  ~Desk() {
    app.reset();
    ImGui_ImplSDLRenderer3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    SDL_DestroyRenderer(renderer_);
    SDL_DestroyWindow(window_);
    gRects.clear(), gNames.clear();
  }

  void frame(int n = 1) {
    while (n-- > 0) {
      SDL_PumpEvents();
      SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
      runPosted();
      app->tick();
      app->drawWindows();
      gNewRects.clear(), gNewNames.clear();
      ImGui_ImplSDLRenderer3_NewFrame();
      ImGui_ImplSDL3_NewFrame();
      ImGui::GetIO().DeltaTime = 1.0f / 30;
      ImGui::NewFrame();
      app->draw(scale);
      ImGui::Render();
      SDL_RenderClear(renderer_);
      ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer_);
      SDL_FlushRenderer(renderer_);
      gRects.swap(gNewRects), gNames.swap(gNewNames);
    }
  }
  bool waitFor(const std::function<bool()>& f, double seconds = 30) {
    for (const double end = nowSeconds() + seconds; nowSeconds() < end; SDL_Delay(15)) {
      frame();
      if (f()) return true;
    }
    return false;
  }

  // The places of everything with this name, from top to bottom and left to right
  std::vector<ImRect> places(const std::string& name) const {
    std::vector<ImRect> out;
    for (auto [i, end] = gNames.equal_range(name); i != end; ++i)
      if (auto r = gRects.find(i->second); r != gRects.end()) out.push_back(r->second);
    std::stable_sort(out.begin(), out.end(), [](auto& a, auto& b) { return a.Min.y != b.Min.y ? a.Min.y < b.Min.y : a.Min.x < b.Min.x; });
    return out;
  }
  bool there(const std::string& name) const { return !places(name).empty(); }

  void moveTo(float x, float y) {
    SDL_Event e{};
    e.type = SDL_EVENT_MOUSE_MOTION, e.motion.windowID = SDL_GetWindowID(window_), e.motion.x = x, e.motion.y = y;
    ImGui_ImplSDL3_ProcessEvent(&e);
    frame();
  }
  void press(bool down, Uint8 button = SDL_BUTTON_LEFT) {
    SDL_Event e{};
    e.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
    e.button.windowID = SDL_GetWindowID(window_), e.button.button = button, e.button.down = down;
    ImGui_ImplSDL3_ProcessEvent(&e);
    frame();
  }
  bool click(const std::string& name, size_t which = 0) {
    const auto all = places(name);
    if (which >= all.size()) return std::printf("FAIL nothing called '%s' (%zu)\n", name.c_str(), which), ++failures, false;
    moveTo(all[which].GetCenter().x, all[which].GetCenter().y);
    press(true), press(false);
    frame(5);  // a form that grows needs a moment
    return true;
  }
  void key(SDL_Keycode k, SDL_Scancode s, SDL_Keymod mod = SDL_KMOD_NONE) {
    for (bool down : {true, false}) {
      SDL_Event e{};
      e.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
      e.key.windowID = SDL_GetWindowID(window_), e.key.key = k, e.key.scancode = s, e.key.mod = mod, e.key.down = down;
      ImGui_ImplSDL3_ProcessEvent(&e);
      frame(2);
    }
  }
  void escape() { key(SDLK_ESCAPE, SDL_SCANCODE_ESCAPE); }
  // Replaces what is in a field
  void type(const std::string& field, const std::string& text, size_t which = 0) {
    if (!click(field, which)) return;
    key(SDLK_A, SDL_SCANCODE_A, SDL_KMOD_CTRL);
    key(SDLK_BACKSPACE, SDL_SCANCODE_BACKSPACE);
    SDL_Event e{};
    e.type = SDL_EVENT_TEXT_INPUT, e.text.windowID = SDL_GetWindowID(window_), e.text.text = text.c_str();
    ImGui_ImplSDL3_ProcessEvent(&e);
    frame(2);
    key(SDLK_TAB, SDL_SCANCODE_TAB);
  }
  void choose(const std::string& combo, const std::string& option) {
    click(combo);
    click(option);
  }

  Store saved() const {
    Store s;
    std::string note;
    return loadStore(dir, note);
  }
  SDL_Color pixel(int x, int y) {
    SDL_Color c{};
    const SDL_Rect r{x, y, 1, 1};
    if (SDL_Surface* s = SDL_RenderReadPixels(renderer_, &r)) SDL_ReadSurfacePixel(s, 0, 0, &c.r, &c.g, &c.b, &c.a), SDL_DestroySurface(s);
    return c;
  }
  // How many different colours there are in a part of the window: a picture has many, a black hole one
  size_t coloursIn(const ImRect& r, SDL_Window* of = nullptr) {
    std::vector<Uint32> seen;
    const SDL_Rect q{static_cast<int>(r.Min.x), static_cast<int>(r.Min.y), static_cast<int>(r.GetWidth()), static_cast<int>(r.GetHeight())};
    SDL_Surface* s = SDL_RenderReadPixels(of ? SDL_GetRenderer(of) : renderer_, &q);
    SDL_Surface* c = s ? SDL_ConvertSurface(s, SDL_PIXELFORMAT_XRGB8888) : nullptr;
    for (int y = 0; c && y < c->h; y += 2)
      for (int x = 0; x < c->w; x += 2) seen.push_back(*reinterpret_cast<Uint32*>(static_cast<Uint8*>(c->pixels) + y * c->pitch + x * 4));
    SDL_DestroySurface(c), SDL_DestroySurface(s);
    std::sort(seen.begin(), seen.end());
    return static_cast<size_t>(std::unique(seen.begin(), seen.end()) - seen.begin());
  }
  // The made-up picture is a white ball on black. Is it there?
  bool ball(const ImRect& r, SDL_Window* of = nullptr) {
    const SDL_Rect q{static_cast<int>(r.Min.x), static_cast<int>(r.Min.y), static_cast<int>(r.GetWidth()), static_cast<int>(r.GetHeight())};
    SDL_Surface* s = SDL_RenderReadPixels(of ? SDL_GetRenderer(of) : renderer_, &q);
    SDL_Surface* c = s ? SDL_ConvertSurface(s, SDL_PIXELFORMAT_XRGB8888) : nullptr;
    int white = 0;
    for (int y = 0; c && y < c->h; ++y)
      for (int x = 0; x < c->w; ++x) white += (*reinterpret_cast<Uint32*>(static_cast<Uint8*>(c->pixels) + y * c->pitch + x * 4) & 0xf0f0f0) == 0xf0f0f0;
    SDL_DestroySurface(c), SDL_DestroySurface(s);
    return white > 150;
  }
  void picture(const std::string& file, SDL_Window* of = nullptr) {  // to look at when something fails
    if (SDL_Surface* s = SDL_RenderReadPixels(of ? SDL_GetRenderer(of) : renderer_, nullptr)) SDL_SavePNG(s, file.c_str()), SDL_DestroySurface(s);
  }

  std::unique_ptr<ui::App> app;
  std::string dir;
  float scale = 1;

 private:
  SDL_Window* window_;
  SDL_Renderer* renderer_;
};

StreamConfig stream(Kind k, const char* name, int port) {
  StreamConfig c = defaults(k);
  c.name = name, c.port = port;
  if (isSend(k)) c.host = "127.0.0.1";
  return c;
}
Store with(std::vector<StreamConfig> all) {
  Store s;
  s.streams = std::move(all);
  return s;
}

// ---- What people do -----------------------------------------------------------------

void newScreenStream() {
  Desk d({});
  CHECK(!d.there("run"));
  d.click("Send a screen");
  CHECK(d.there("cancel"));
  d.click("save");  // no address yet: the form stays and says so
  CHECK(d.there("cancel") && d.saved().streams.empty());
  d.type("##name", "  Game  ");
  d.type("##host", "studio.local");
  d.click("part", 1);  // 720p
  d.click("part", 6);  // 30 pictures per second
  d.click("cursor");
  d.click("auto");
  d.click("Advanced");
  d.choose("##enc", "Processor (x264)");
  d.choose("##rc", "Constant quality");
  d.choose("##speed", "fast");
  d.click("save");
  CHECK(!d.there("cancel"));
  const Store s = d.saved();
  CHECK(s.streams.size() == 1);
  if (s.streams.size() != 1) return d.picture("/tmp/kk-ui-screen.png");
  const StreamConfig& c = s.streams[0];
  CHECK(c.kind == Kind::SendScreen && c.name == "Game" && c.host == "studio.local");
  CHECK(c.width == 1280 && c.height == 720 && c.fps == 30 && !c.showCursor && c.autoStart);
  CHECK(c.encoder == "x264" && c.rateControl == "cqp" && c.speedPreset == "fast");
  CHECK(s.settings.recentHosts.size() == 1 && s.settings.recentHosts[0] == "studio.local");

  // The next one starts with the address used before, and may not take the same name
  d.click("Send sound");
  d.type("##name", "Game");
  d.click("save");
  CHECK(d.there("cancel") && d.saved().streams.size() == 1);
  d.type("##name", "");  // empty: the app thinks of one
  d.click("save");
  CHECK(d.saved().streams.size() == 2 && d.saved().streams[1].host == "studio.local" && !d.saved().streams[1].name.empty());
}

void sizesAndNumbers() {
  Desk d({});
  d.click("Send a screen");
  d.type("##host", "a");
  d.click("part", 5);  // another size
  CHECK(d.places("##n").size() == 4);  // port, width, height, data
  d.type("##n", "1601", 1);
  d.type("##n", "99999", 2);
  d.type("##n", "2500", 3);  // any number, not only whole megabits
  d.click("step", 1);  // port + 1
  d.click("save");
  const Store s = d.saved();
  CHECK(s.streams.size() == 1);
  if (s.streams.empty()) return d.picture("/tmp/kk-ui-sizes.png");
  CHECK(s.streams[0].width == 1600 && s.streams[0].height == 4320 && s.streams[0].videoKbps == 2500 && s.streams[0].port == 5011);
}

void soundStreams() {
  Desk d({});
  d.click("Receive sound");
  d.click("virtual");
  d.type("##vname", "My-Mic");
  d.click("also");
  d.click("part", 1);  // AAC
  d.click("Advanced");
  d.choose("##ch", "7, surround 6.1");
  d.click("part", 2);  // 44.1 kHz
  d.type("##listen", "127.0.0.1");
  CHECK(d.places("##n").size() == 5);  // port, delay, buffer time, latency time, network buffer
  d.type("##n", "250", 2);
  d.type("##n", "30", 3);
  d.type("##n", "4097", 4);
  d.click("save");
  Store s = d.saved();
  CHECK(s.streams.size() == 1);
  if (s.streams.empty()) return d.picture("/tmp/kk-ui-sound.png");
  CHECK(s.streams[0].virtualDevice && s.streams[0].virtualName == "My-Mic" && s.streams[0].alsoSpeakers);
  CHECK(s.streams[0].codec == "aac" && s.streams[0].channels == 7 && s.streams[0].sampleRate == 44100);
  CHECK(s.streams[0].host == "127.0.0.1" && s.streams[0].outputDelayMs == 250 && s.streams[0].latencyMs == 30 && s.streams[0].socketBuffer == 4097);

  // A second one can't listen on the same port
  const int port = s.streams[0].port;
  d.click("Receive a screen");
  d.type("##n", std::to_string(port));
  d.click("save");
  CHECK(d.there("cancel") && d.saved().streams.size() == 1);
  d.escape();
  CHECK(!d.there("cancel"));

  d.click("Send sound");
  d.type("##host", "a");
  d.click("Advanced");
  d.click("part", 3);  // made for speech
  d.click("save");
  s = d.saved();
  CHECK(s.streams.size() == 2 && s.streams[1].opusMode == "voip" && s.streams[1].device.empty());

  // Change it afterwards
  d.click("edit", 1);
  d.type("##name", "Renamed");
  d.click("virtual");
  d.click("save");
  s = d.saved();
  CHECK(s.streams.size() == 2 && s.streams[1].name == "Renamed" && s.streams[1].virtualDevice);

  // Copies get names of their own, also the one other programs see
  for (int i = 0; i < 2; ++i) d.click("more", 0), d.click("Make a copy"), d.click("save");
  s = d.saved();
  CHECK(s.streams.size() == 4 && s.streams[2].virtualName == "My-Mic-copy" && s.streams[3].virtualName == "My-Mic-copy-2");
  d.click("edit", 3);
  d.type("##vname", "My-Mic");
  d.click("save");
  CHECK(d.there("cancel"));  // that one is taken
  d.escape();
  CHECK(d.saved().streams[3].virtualName == "My-Mic-copy-2");
}

// Whatever is typed in a number field, what is kept stays within its limits
void limits() {
  Desk d(with({stream(Kind::SendScreen, "Picture", 5700), stream(Kind::ReceiveSound, "Mic", 5704)}));
  for (size_t card = 0; card < 2; ++card) {
    d.click("edit", card);
    d.click("Advanced");
    const size_t fields = d.places("##n").size();
    CHECK(fields > 1);
    for (size_t i = 0; i < fields; ++i) d.type("##n", i % 2 ? "999999999" : "-5", i);
    d.click("save");
    CHECK(!d.there("cancel"));
  }
  auto within = [](int value, int low, int high) { return value == low || value == high; };
  const Store s = d.saved();
  const StreamConfig &screen = s.streams[0], &mic = s.streams[1];
  CHECK(within(screen.port, 1024, 65535) && within(mic.port, 1024, 65535));
  CHECK(within(screen.videoKbps, 500, 200000) && within(screen.socketBuffer, 0, 64 << 20));
  CHECK(within(mic.delayMs, 0, 5000) && within(mic.outputDelayMs, 0, 10000) && within(mic.latencyMs, 0, 10000) && within(mic.socketBuffer, 0, 64 << 20));
}

void cardMenu() {
  StreamConfig a = stream(Kind::SendSound, "One", 5700), b = stream(Kind::SendScreen, "Two", 5702);
  Desk d(with({a, b}));
  d.click("auto");
  CHECK(d.saved().streams[0].autoStart);
  d.click("more");
  d.click("Start with the app");
  CHECK(!d.saved().streams[0].autoStart);

  d.click("more");
  d.click("Make a copy");
  d.click("save");
  Store s = d.saved();
  CHECK(s.streams.size() == 3 && s.streams[2].name == "One copy" && s.streams[2].port != 5700 && s.streams[2].id != s.streams[0].id);

  d.click("more");
  d.click("How to receive this");
  d.click("copy");
  char* clip = SDL_GetClipboardText();
  CHECK(std::strstr(clip, "m=audio 5700"));
  SDL_free(clip);
  d.click("close");
  CHECK(!d.there("copy"));

  // The right mouse button opens the menu where it was pressed
  d.moveTo(300, d.places("more")[0].Min.y);
  d.press(true, SDL_BUTTON_RIGHT), d.press(false, SDL_BUTTON_RIGHT);
  d.frame(3);
  CHECK(d.there("Change") && d.places("Change")[0].Min.x >= 295 && d.places("Change")[0].Min.x < 330);
  d.click("Change");
  CHECK(d.there("save"));
  d.escape();
  d.click("more", 1);
  d.click("Look at it large");
  CHECK(d.there("back") && !d.there("run"));
  d.escape();

  d.click("more", 0);
  d.click("Remove");
  CHECK(d.saved().streams.size() == 2 && d.saved().streams[0].name == "Two");
  d.click("undo");  // back in its old place
  CHECK(d.saved().streams.size() == 3 && d.saved().streams[0].name == "One");
  d.click("more", 2);
  d.click("Remove");
  CHECK(d.saved().streams.size() == 2);
  CHECK(d.waitFor([&] { return !d.there("undo"); }, 11));  // the offer goes away by itself
}

double contrast(const ImVec4& a, const ImVec4& b) {
  auto light = [](const ImVec4& c) {
    auto f = [](double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
    return 0.2126 * f(c.x) + 0.7152 * f(c.y) + 0.0722 * f(c.z);
  };
  const double x = light(a), y = light(b);
  return (std::max(x, y) + 0.05) / (std::min(x, y) + 0.05);
}

void themes() {
  Desk d(with({stream(Kind::SendSound, "One", 5700)}));
  const std::pair<const char*, const char*> all[] = {{"Kompas dark", "kompas-dark"}, {"Dark", "dark"}, {"Kompas light", "kompas-light"}, {"Light", "light"}, {"Same as the system", "system"}};
  for (auto& [label, id] : all) {
    d.click("theme");
    d.click(label);
    d.frame(3);
    CHECK(d.saved().settings.theme == id);
    const ui::Theme& t = ui::look.theme;
    // Everything people read has to be readable, on the page and on the cards
    for (const ImVec4& on : {t.bg, t.bg2, t.surface}) CHECK(contrast(t.ink, on) >= 7 && contrast(t.ink2, on) >= 4.5);
    CHECK(contrast(t.onAccent, t.accent) >= 4.5);
    CHECK(contrast(t.mark, t.bg2) >= 3);
    const SDL_Color c = d.pixel(300, 260);  // inside the card, beside the text
    CHECK(std::abs(c.r - t.bg2.x * 255) < 60 && std::abs(c.b - t.bg2.z * 255) < 60);
  }
  d.click("theme");
  d.click("Movement");
  CHECK(!d.saved().settings.motion);

  d.click("theme");
  d.click("My own colours");
  CHECK(d.there("done"));
  d.click("reset");
  d.click("done");
  const Store s = d.saved();
  CHECK(s.settings.theme == "own" && s.settings.hasOwn && s.settings.own.background == OwnColors{}.background);
  CHECK(!d.there("done"));
  d.scale = 2;  // a screen with small pixels
  d.frame(3);
  CHECK(d.places("theme")[0].GetWidth() == 80);
}

// A stream in a window of its own, which has to go on when the main window is hidden
void ownWindow() {
  StreamConfig out = stream(Kind::SendScreen, "Out", 5716), in = stream(Kind::ReceiveScreen, "In", 5716);
  out.encoder = "x264", out.width = 640, out.height = 360, out.fps = 30;
  Desk d(with({out, in}));
  auto open = [&] { return d.app->windows().size(); };
  auto send = [&](SDL_EventType type, float x = 0, float y = 0, SDL_Keycode key = 0) {
    SDL_Event e{};
    e.type = type, e.window.windowID = SDL_GetWindowID(d.app->windows()[0]->window());
    if (type == SDL_EVENT_MOUSE_MOTION) e.motion.x = x, e.motion.y = y;
    if (type == SDL_EVENT_MOUSE_BUTTON_DOWN || type == SDL_EVENT_MOUSE_BUTTON_UP) e.button.button = SDL_BUTTON_LEFT, e.button.x = x, e.button.y = y;
    if (type == SDL_EVENT_KEY_DOWN || type == SDL_EVENT_KEY_UP) e.key.key = key, e.key.scancode = SDL_SCANCODE_ESCAPE;
    CHECK(d.app->windowEvent(e));
    d.frame();
  };
  auto press = [&](float x, float y, int times = 1) {
    send(SDL_EVENT_MOUSE_MOTION, x, y);
    while (times-- > 0 && open()) send(SDL_EVENT_MOUSE_BUTTON_DOWN, x, y), open() ? send(SDL_EVENT_MOUSE_BUTTON_UP, x, y) : void();
    d.frame(2);
  };
  auto escape = [&] {
    send(SDL_EVENT_KEY_DOWN, 0, 0, SDLK_ESCAPE);
    if (open()) send(SDL_EVENT_KEY_UP, 0, 0, SDLK_ESCAPE);
    d.frame(2);
  };
  auto full = [&] { return (SDL_GetWindowFlags(d.app->windows()[0]->window()) & SDL_WINDOW_FULLSCREEN) != 0; };
  // On a busy computer the two clicks can be seconds apart, and they have to count as a double one there as well.
  auto patient = [&] {
    ImGuiContext* own = ImGui::GetCurrentContext();
    ImGui::SetCurrentContext(d.app->windows()[0]->context());
    ImGui::GetIO().MouseDoubleClickTime = 3600, ImGui::GetIO().MouseSingleClickDelay = 3601;
    ImGui::SetCurrentContext(own);
  };

  d.click("more", 1);
  d.click("Open in its own window");
  CHECK(open() == 1);
  if (open() != 1) return;
  SDL_Window* w = d.app->windows()[0]->window();
  CHECK(d.waitFor([&] { return std::string(SDL_GetWindowTitle(w)) == "In - KK Caster"; }));
  CHECK(d.coloursIn({200, 200, 760, 340}, w) > 1);  // it says that the stream is stopped
  d.click("more", 1);
  d.click("Open in its own window");  // the same one
  CHECK(open() == 1);

  d.app->setShown(false);  // the main window is in the tray
  d.app->trayChosen(100), d.app->trayChosen(101);
  const ImRect middle{100, 100, 860, 500};
  const bool live = d.waitFor([&] { return FakeTray::tip == "2 streams are live" && d.ball(middle, w); });
  CHECK(live);
  if (!live) d.picture("/tmp/kk-ui-own.png", w);
  CHECK(d.app->windowsWait() <= 1000);

  press(400, 300);  // the bar appears, and goes away by itself
  const size_t bar = d.coloursIn({0, 0, 300, 50}, w);
  CHECK(bar > 3);
  press(960 - 8 - 36 - 8 - 18, 26);
  CHECK(full());
  escape();
  CHECK(!full() && open() == 1);
  patient();
  press(400, 300, 2);
  CHECK(full());
  press(500, 300, 2);  // somewhere else, or it counts as the third click
  CHECK(!full());

  d.app->trayChosen(101);
  CHECK(d.waitFor([&] { return !d.app->windows().empty() && FakeTray::label(101) == "Start In"; }));
  CHECK(open() == 1);  // it stays, for when the stream starts again
  escape();
  CHECK(open() == 0);

  d.app->setShown(true);
  d.click("view", 0);  // from the large view
  d.click("own");
  CHECK(open() == 1 && d.there("run"));
  send(SDL_EVENT_WINDOW_CLOSE_REQUESTED);
  CHECK(open() == 0 && !d.app->quit && d.app->ask == ui::App::Ask::Nothing);
  d.click("more", 0);
  d.click("Open in its own window");
  CHECK(open() == 1);
  CHECK(d.waitFor([&] { return d.there("picture") && d.coloursIn(d.places("picture")[0]) > 5; }));  // the card goes on as well
  press(960 - 8 - 18, 26);  // its own close button
  CHECK(open() == 0);
  d.click("more", 0);
  d.click("Open in its own window");
  d.click("more", 0);
  d.click("Remove");
  d.frame();
  CHECK(open() == 0);  // nothing left to show
}

void liveStreams() {
  StreamConfig out = stream(Kind::SendScreen, "Out", 5710), in = stream(Kind::ReceiveScreen, "In", 5710);
  out.encoder = "x264", out.width = 640, out.height = 360, out.fps = 30;
  Desk d(with({out, in}));
  CHECK(FakeTray::tip == "Nothing is streaming" && FakeTray::label(100) == "Start Out" && FakeTray::label(101) == "Start In");
  CHECK(!d.app->animating() && !d.app->anyRunning());
  d.click("run", 0);
  d.app->trayChosen(101);
  const bool live = d.waitFor([] { return FakeTray::tip == "2 streams are live"; });
  CHECK(live);
  if (!live) d.picture("/tmp/kk-ui-live.png");
  CHECK(FakeTray::all == "2 streams are live\nOut: Live\nIn: Live");
  CHECK(d.app->animating() && d.app->anyRunning());
  CHECK(FakeTray::label(100) == "Stop Out");
  CHECK(d.waitFor([&] { return d.places("picture").size() == 2; }));
  for (auto& r : d.places("picture")) CHECK(d.coloursIn(r) > 5);
  d.frame(40);  // long enough for the line with the speed

  d.click("view", 1);
  CHECK(!d.there("run") && d.there("full"));
  CHECK(d.app->pace(true) < 0.02);  // a picture people look at has to move smoothly
  CHECK(d.waitFor([&] { return d.ball({30, 320, 1070, 940}); }));
  d.click("full");
  CHECK(!d.there("back"));
  d.escape();
  CHECK(d.there("back"));
  d.escape();
  CHECK(d.there("run"));
  CHECK(d.app->pace(false) > d.app->pace(true) && d.app->pace(true) > 0.05);  // and otherwise it's a waste

  d.app->setShown(false);
  d.click("more", 0);
  d.click("Choose another screen");
  CHECK(d.waitFor([] { return FakeTray::tip == "2 streams are live"; }));
  d.click("edit", 0);
  d.click("start");  // save and restart
  CHECK(d.waitFor([] { return FakeTray::tip == "2 streams are live"; }));
  d.click("run", 0);
  CHECK(d.waitFor([] { return FakeTray::tip == "1 stream is live" || FakeTray::tip == "Nothing is streaming"; }));
  d.app->trayChosen(101);
  CHECK(d.waitFor([&] { return !d.app->anyRunning(); }));
  d.app->trayChosen(1);
  CHECK(d.app->ask == ui::App::Ask::Show);
  d.click("quit");
  CHECK(d.app->quit);
}

void liveSound() {
  StreamConfig in = stream(Kind::ReceiveSound, "In", 5720), out = stream(Kind::SendSound, "Out", 5720);
  in.virtualDevice = true, in.virtualName = "KK-Ui-Mic";
  out.device = "kktest.monitor";
  Desk d(with({in, out}));
  d.click("run", 1);
  d.click("run", 0);
  CHECK(d.waitFor([] { return FakeTray::tip == "2 streams are live"; }));
  d.waitFor([] { return false; }, 1.5);
  CHECK(d.coloursIn({34, 150, 200, 240}) > 3);  // the moving bars
}

void afterACrash() {
  StreamConfig a = stream(Kind::ReceiveScreen, "Auto", 5730), b = stream(Kind::ReceiveScreen, "Manual", 5732);
  a.autoStart = true;
  Desk d(with({a, b}));
  d.app->explainCrash();
  d.frame(2);
  CHECK(!d.app->anyRunning());
  d.click("start-all");
  CHECK(d.app->anyRunning() && FakeTray::label(100) == "Stop Auto" && FakeTray::label(101) == "Start Manual");
  CHECK(!d.there("start-all"));
}

// The very first start, and what is left after the last stream is gone
void nothingYet() {
  FakeTray::menu.clear(), FakeTray::tip.clear(), FakeTray::pixels = 0;
  Desk d(with({}));
  CHECK(FakeTray::label(100).empty() && FakeTray::menu.front().label == "Open KK Caster" && FakeTray::menu.back().label == "Quit");
  CHECK(FakeTray::pixels > 0 && !FakeTray::tip.empty());
  d.app->explainTrayOnce();
  d.click("Receive sound");
  d.type("##name", "Music \xc3\xa9");
  d.click("virtual");
  d.click("save");
  CHECK(FakeTray::label(100) == "Start Music \xc3\xa9");
  // Names that become the same for other programs
  d.click("Receive sound");
  d.type("##name", "Music \xc3\xa8");
  d.click("virtual");
  d.click("save");
  CHECK(d.there("cancel"));
  d.escape();
  // Someone else has the name now, so the old one can't come back
  d.click("more"), d.click("Remove");
  CHECK(FakeTray::label(100).empty() && d.there("undo"));
  d.click("Receive sound");
  d.type("##name", "Music \xc3\xa9");
  d.click("save");
  CHECK(!d.there("undo") && d.saved().streams.size() == 1);
}

// Hiding the window, and what the menu of the tray icon offers. What happens to the window itself is
// in program_test.py.
void hiding() {
  using Ask = ui::App::Ask;
  Desk d(with({stream(Kind::SendSound, "One", 5750)}));
  d.app->setOpen(true);
  CHECK(FakeTray::label(1) == "Open KK Caster" && FakeTray::label(3) == "Hide window");
  d.click("hide");
  CHECK(std::exchange(d.app->ask, Ask::Nothing) == Ask::Hide);
  d.app->trayChosen(3);
  CHECK(std::exchange(d.app->ask, Ask::Nothing) == Ask::Hide);
  d.app->setOpen(false);
  CHECK(FakeTray::label(1) == "Open KK Caster" && FakeTray::label(3).empty());

  // A new stream from the menu opens the window with the form, for each kind
  const std::pair<int, const char*> kinds[] = {{10, "Send a screen"}, {11, "Send sound"}, {12, "Receive a screen"}, {13, "Receive sound"}};
  for (auto& [id, label] : kinds) {
    CHECK(FakeTray::label(id) == label);
    d.app->trayChosen(id);
    d.frame(5);
    CHECK(std::exchange(d.app->ask, Ask::Nothing) == Ask::Show && d.there("cancel"));
    CHECK(d.there("##host") == (id < 12));
    d.escape();
    CHECK(!d.there("cancel"));
  }
  // What someone was typing stays
  d.click("Receive sound");
  d.type("##name", "Half done");
  d.app->trayChosen(10);
  d.frame(5);
  CHECK(!d.there("##host"));
  d.click("save");
  CHECK(d.saved().streams.size() == 2 && d.saved().streams[1].name == "Half done");

  FakeTray::there = false;
  d.app->explainNoTray();
  d.frame(2);
  FakeTray::there = true;
}

void takenOver() {
  Store s = with({stream(Kind::ReceiveScreen, "Old", 5740)});
  s.streams[0].autoStart = s.imported = true;
  Desk d(std::move(s), "Taken over.");
  d.app->startAutomatic();
  CHECK(!d.app->anyRunning());  // the old program may still use the port
  CHECK(d.saved().streams.size() == 1 && !d.saved().imported);  // but the next time it starts
}

}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IOLBF, 1024);
  g_setenv("KK_CASTER_TEST_SCREEN", "1", TRUE);
  SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
  gst_init(&argc, &argv);
  if (!SDL_Init(SDL_INIT_VIDEO)) return std::printf("no window: %s\n", SDL_GetError()), 1;
  const std::pair<const char*, void (*)()> all[] = {
      {"new-screen", newScreenStream}, {"sizes", sizesAndNumbers}, {"sound", soundStreams},  {"menu", cardMenu},     {"themes", themes},
      {"limits", limits},              {"nothing-yet", nothingYet}, {"hiding", hiding},
      {"live", liveStreams},           {"live-sound", liveSound},  {"own-window", ownWindow},  {"crash", afterACrash},   {"taken-over", takenOver}};
  for (auto& [name, f] : all)
    if (argc < 2 || std::string(argv[1]) == name) f();
  SDL_Quit();
  std::printf(failures ? "%d checks failed\n" : "all checks passed\n", failures);
  return failures != 0;
}

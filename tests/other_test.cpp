// Compiles the Windows and macOS parts on Linux, with stand-ins for the calls into SDL's tray.
// The devices come from whatever GStreamer finds here, so the same code runs as there.
#include <SDL3/SDL.h>
#include <gst/gst.h>

#include <cstdio>
#include <string>
#include <vector>

#include "platform/platform.h"
#include "platform/tray.h"

using namespace kk;

static int failures = 0;
#define CHECK(x) \
  do { \
    if (!(x)) std::printf("%s:%d: %s\n", __FILE__, __LINE__, #x), ++failures; \
  } while (0)

// The linker puts these in the place of SDL's own (see cmake/tests.cmake).
struct Entry {
  std::string label;
  SDL_TrayCallback callback = nullptr;
  void* data = nullptr;
};
static std::vector<Entry*> gMenu;
static std::string gTip, gMessage;
static int gIconSize = 0, gTrays = 0;
static bool gNoTray = false;
static int gObject;  // anything with an address

extern "C" {
SDL_Tray* __wrap_SDL_CreateTray(SDL_Surface* icon, const char* tip) {
  if (gNoTray) return nullptr;
  gIconSize = icon->w, gTip = tip, ++gTrays;
  return reinterpret_cast<SDL_Tray*>(&gObject);
}
void __wrap_SDL_DestroyTray(SDL_Tray*) { --gTrays; }
SDL_TrayMenu* __wrap_SDL_CreateTrayMenu(SDL_Tray*) { return reinterpret_cast<SDL_TrayMenu*>(&gObject); }
SDL_TrayMenu* __wrap_SDL_GetTrayMenu(SDL_Tray*) { return reinterpret_cast<SDL_TrayMenu*>(&gObject); }
void __wrap_SDL_SetTrayIcon(SDL_Tray*, SDL_Surface* icon) { gIconSize = icon->w; }
void __wrap_SDL_SetTrayTooltip(SDL_Tray*, const char* tip) { gTip = tip; }
SDL_TrayEntry* __wrap_SDL_InsertTrayEntryAt(SDL_TrayMenu*, int, const char* label, SDL_TrayEntryFlags) {
  gMenu.push_back(new Entry{label ? label : "-"});
  return reinterpret_cast<SDL_TrayEntry*>(gMenu.back());
}
void __wrap_SDL_RemoveTrayEntry(SDL_TrayEntry* e) {
  std::erase(gMenu, reinterpret_cast<Entry*>(e));
  delete reinterpret_cast<Entry*>(e);
}
void __wrap_SDL_SetTrayEntryCallback(SDL_TrayEntry* e, SDL_TrayCallback f, void* data) {
  reinterpret_cast<Entry*>(e)->callback = f, reinterpret_cast<Entry*>(e)->data = data;
}
bool __wrap_SDL_ShowSimpleMessageBox(SDL_MessageBoxFlags, const char* title, const char* text, SDL_Window*) {
  gMessage = std::string(title) + ": " + text;
  return true;
}
}

static void tray() {
  auto icon = [](int size) { return TrayIcon{size, std::vector<unsigned char>(static_cast<size_t>(size * size * 4), 200)}; };
  int chosen = 0;
  gNoTray = true;
  {
    auto t = makeTray([] {}, [](int) {});
    t->update({{1, "Open"}}, "tip", {icon(32)});
    CHECK(!t->visible());  // so the window may not hide
  }
  gNoTray = false;
  auto t = makeTray([] {}, [&](int id) { chosen = id; });
  t->update({{1, "Open"}, {}, {2, "Quit"}}, "one", {icon(16), icon(32), icon(64)});
  CHECK(t->visible() && gTrays == 1 && gIconSize == 32 && gTip == "one");
  CHECK(gMenu.size() == 3 && gMenu[0]->label == "Open" && gMenu[1]->label == "-" && !gMenu[1]->callback);
  t->update({{1, "Open"}, {100, "Stop A"}, {}, {2, "Quit"}}, "two", {icon(16)});
  CHECK(gTrays == 1 && gMenu.size() == 4 && gTip == "two" && gIconSize == 16);
  gMenu[1]->callback(gMenu[1]->data, nullptr);
  CHECK(chosen == 0);  // not while the menu is still open
  runPosted();
  CHECK(chosen == 100);
  t.reset();
  CHECK(gTrays == 0);
  notify("Title", "text");
  CHECK(gMessage == "Title: text");
  CHECK(claimSingleInstance([] {}));
}

static void screens() {
  StreamConfig c = defaults(Kind::SendScreen);
  std::unique_ptr<ScreenGrant> grant;
  auto r = askForScreen(c, [&](ScreenAnswer a) { grant = std::move(a.grant); }, [] {});
  CHECK(r && grant && screenChosenByNumber());
  std::string error;
  CHECK(grant && grant->open(error).type != ScreenSource::Type::PipeWire && error.empty());
  g_setenv("KK_CASTER_TEST_SCREEN", "1", TRUE);
  CHECK(grant && grant->open(error).type == ScreenSource::Type::Test);
}

static void sound() {
  std::string error;
  CHECK(!virtualDevicesSupported() && !makeVirtualDevice({}, error) && !error.empty());
  const auto in = listAudioDevices(true), out = listAudioDevices(false);
  if (in.empty() || out.empty()) return void(std::printf("no sound server here: the device lists were not checked\n"));
  auto has = [](const std::vector<AudioDevice>& all, const char* id) {
    for (auto& d : all)
      if (d.id == id && !d.label.empty()) return true;
    return false;
  };
  CHECK(has(out, "kktest") && has(in, "kktest.monitor"));
  const SoundInput chosen = pickInput("kktest.monitor");
  CHECK(chosen.id == "kktest.monitor" && !chosen.label.empty() && chosen.problem.empty());
  CHECK(pickInput("").id.empty());  // the system follows its own default
}

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  tray();
  screens();
  sound();
  std::printf(failures ? "%d checks failed\n" : "all checks passed\n", failures);
  return failures != 0;
}

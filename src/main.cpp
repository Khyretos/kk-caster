// Starts the app and decides when to draw: only when something changed, and never while nobody can see it.
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <gst/gst.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <utility>

#include "core/check.h"
#include "core/config.h"
#include "core/crash.h"
#include "core/log.h"
#include "core/stream.h"
#include "icon_16.h"
#include "icon_22.h"
#include "icon_24.h"
#include "icon_32.h"
#include "icon_48.h"
#include "icon_64.h"
#include "icon_128.h"
#include "imgui.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlrenderer3.h"
#include "platform/platform.h"
#include "platform/tray.h"
#include "ui/app.h"
#ifdef __linux__
#ifdef __GLIBC__
#include <malloc.h>
#endif
#include "platform/linux_glib.h"
#endif
#ifdef _WIN32
#include <windows.h>
#endif

namespace {

std::atomic<bool> gStop{false};
Uint32 gWakeEvent = 0;
std::atomic<bool> gWakePending{false};

SDL_Surface* png(const unsigned char* data, size_t n) { return SDL_LoadPNG_IO(SDL_IOFromConstMem(data, n), true); }

kk::TrayIcon trayIcon(const unsigned char* data, size_t n) {
  kk::TrayIcon out;
  SDL_Surface* s = png(data, n);
  if (!s) return out;
  SDL_Surface* rgba = SDL_ConvertSurface(s, SDL_PIXELFORMAT_RGBA32);
  SDL_DestroySurface(s);
  if (!rgba) return out;
  out.size = rgba->w;
  out.rgba.resize(static_cast<size_t>(rgba->w) * rgba->h * 4);
  for (int y = 0; y < rgba->h; ++y) std::memcpy(&out.rgba[static_cast<size_t>(y) * rgba->w * 4], static_cast<Uint8*>(rgba->pixels) + y * rgba->pitch, rgba->w * 4);
  SDL_DestroySurface(rgba);
  return out;
}

int help() {
  std::puts("KK Caster " KK_VERSION "\n\n"
            "  --hidden     start in the tray, without a window\n"
            "  --version    show the version");
  std::fputs(kk::kCheckHelp, stdout);
  std::puts("\nSettings and log: the kk-caster folder in your configuration folder,\n"
            "or the folder named in KK_CASTER_CONFIG_DIR.");
  return 0;
}

// The portable version brings GStreamer along: its plugins are in a folder next to the program.
void usePluginsBeside(const std::string& configDir) {
  const char* base = SDL_GetBasePath();
  if (!base) return;
  const std::string plugins = std::string(base) + "plugins";
  if (!g_file_test(plugins.c_str(), G_FILE_TEST_IS_DIR)) return;
  const std::string pipewire = std::string(base) + "pipewire";  // Linux
  if (g_file_test(pipewire.c_str(), G_FILE_TEST_IS_DIR)) {
    g_setenv("PIPEWIRE_MODULE_DIR", (pipewire + "/modules").c_str(), TRUE);
    g_setenv("SPA_PLUGIN_DIR", (pipewire + "/spa").c_str(), TRUE);
    g_setenv("PIPEWIRE_CONFIG_DIR", pipewire.c_str(), TRUE);
  }
  g_setenv("GST_PLUGIN_SYSTEM_PATH_1_0", plugins.c_str(), TRUE);
  g_setenv("GST_REGISTRY_1_0", (configDir + "/plugins.bin").c_str(), TRUE);
  const std::string scanner = std::string(base) + "gst-plugin-scanner";
  if (g_file_test(scanner.c_str(), G_FILE_TEST_IS_EXECUTABLE)) g_setenv("GST_PLUGIN_SCANNER_1_0", scanner.c_str(), TRUE);
  else g_setenv("GST_REGISTRY_FORK", "no", FALSE);
}

#ifdef _WIN32
// A program with a window gets no text output, unless it is sent to a file or another program.
void useConsole() {
  if (GetFileType(GetStdHandle(STD_OUTPUT_HANDLE)) != FILE_TYPE_UNKNOWN || !AttachConsole(ATTACH_PARENT_PROCESS)) return;
  std::freopen("CONOUT$", "w", stdout);
  std::freopen("CONOUT$", "w", stderr);
}

// Windows ends programs without asking when someone signs out or shuts down. That's no crash.
WNDPROC gSdlWindow = nullptr;
LRESULT CALLBACK noticeEnd(HWND w, UINT m, WPARAM a, LPARAM b) {
  if (m == WM_ENDSESSION && a) kk::closedNormally();
  return CallWindowProcW(gSdlWindow, w, m, a, b);
}
#endif

}  // namespace

int main(int argc, char** argv) {
#ifdef __GLIBC__
  // By default every thread keeps freed memory to itself. Streams have dozens of threads and large
  // pictures, so the program would grow with every restart of a stream.
  mallopt(M_ARENA_MAX, 2);
  mallopt(M_MMAP_THRESHOLD, 4 << 20);  // large pictures go straight back to the system
#endif
#ifdef _WIN32
  if (argc > 1) useConsole();
#endif
  bool hidden = false;
  int test = 0;  // where its options begin
  for (int i = 1; i < argc && !test; ++i) {
    if (!std::strcmp(argv[i], "--hidden")) hidden = true;
    else if (!std::strcmp(argv[i], "--version")) return std::puts("KK Caster " KK_VERSION), 0;
    else if (!std::strcmp(argv[i], "--test")) test = i + 1;
    else return help();
  }

  const std::string dir = kk::configDir();
  if (test) {
    g_mkdir_with_parents(dir.c_str(), 0700);
    usePluginsBeside(dir);
    gst_init(nullptr, nullptr);
    const int result = kk::runCheck({argv + test, argv + argc});
#ifdef __linux__
    kk::stopGlib();
#endif
    return result;
  }
  kk::logOpen(dir);
  std::unique_ptr<kk::ui::App> app;
  if (!kk::claimSingleInstance([&] {
        if (app) app->ask = kk::ui::App::Ask::Show;
      })) {
    std::puts("KK Caster is already running; its window is opened.");
    return 0;
  }
  const bool crashed = kk::crashedLastTime(dir);
  if (crashed) {
    kk::logf("the program crashed last time, so no stream starts by itself now");
    hidden = false;  // say so in the window
  }
  usePluginsBeside(dir);
  GError* err = nullptr;
  if (!gst_init_check(nullptr, nullptr, &err)) {
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "KK Caster", err ? err->message : "GStreamer doesn't start.", nullptr);
    return 1;
  }
  // Programs we open, like the file manager, must not use our plugins
  for (const char* name : {"GST_PLUGIN_SYSTEM_PATH_1_0", "GST_REGISTRY_1_0", "GST_PLUGIN_SCANNER_1_0"}) g_unsetenv(name);
  kk::logf("KK Caster %s, %s", KK_VERSION, gst_version_string());

  SDL_SetAppMetadata("KK Caster", KK_VERSION, "kk-caster");  // also the name of the window for the desktop
  SDL_SetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "1");
  SDL_SetHint(SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE, "0");
  SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");  // the click that brings the window forward also counts
  if (!SDL_Init(SDL_INIT_VIDEO)) {
    kk::logf("no window: %s", SDL_GetError());
    std::fprintf(stderr, "KK Caster can't open a window: %s\n", SDL_GetError());
    return 1;
  }
  gWakeEvent = SDL_RegisterEvents(1);
  kk::setWaker([] {
    if (gWakePending.exchange(true)) return;
    SDL_Event e{};
    e.type = gWakeEvent;
    SDL_PushEvent(&e);
  });
  for (int sig : {SIGINT, SIGTERM}) std::signal(sig, [](int) { gStop = true; });

  SDL_Window* window = SDL_CreateWindow("KK Caster", 980, 700, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN);
  SDL_Renderer* renderer = window ? SDL_CreateRenderer(window, nullptr) : nullptr;
  if (!renderer) {
    kk::logf("no window: %s", SDL_GetError());
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "KK Caster", SDL_GetError(), nullptr);
    return 1;
  }
#ifdef _WIN32
  if (auto* w = static_cast<HWND>(SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr)))
    gSdlWindow = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(w, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(noticeEnd)));
#endif
  SDL_SetRenderVSync(renderer, 1);
  // The size in design pixels stays the same on every screen; `density` is what the system already does itself.
  auto uiScale = [&] {
    const float s = SDL_GetWindowDisplayScale(window) / SDL_GetWindowPixelDensity(window);
    return s >= 0.5f && s <= 5 ? s : 1.0f;
  };
  {
    const float s = uiScale();
    if (s != 1) SDL_SetWindowSize(window, static_cast<int>(980 * s), static_cast<int>(700 * s));
    SDL_SetWindowMinimumSize(window, static_cast<int>(760 * s), static_cast<int>(480 * s));
  }
  if (SDL_Surface* icon = png(icon_48, sizeof icon_48)) {
    if (SDL_Surface* big = png(icon_128, sizeof icon_128)) SDL_AddSurfaceAlternateImage(icon, big), SDL_DestroySurface(big);
    SDL_SetWindowIcon(window, icon);
    SDL_DestroySurface(icon);
  }

  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGui_ImplSDL3_InitForSDLRenderer(window, renderer);
  ImGui_ImplSDLRenderer3_Init(renderer);

  std::string note;
  kk::Store store = kk::loadStore(dir, note);
  app = std::make_unique<kk::ui::App>(window, renderer, dir, std::move(store), note);
  app->attachTray(kk::makeTray([&] { app->ask = kk::ui::App::Ask::Switch; }, [&](int id) { app->trayChosen(id); }),
                  {trayIcon(icon_16, sizeof icon_16), trayIcon(icon_22, sizeof icon_22), trayIcon(icon_24, sizeof icon_24),
                   trayIcon(icon_32, sizeof icon_32), trayIcon(icon_48, sizeof icon_48), trayIcon(icon_64, sizeof icon_64)});
  if (!hidden) SDL_ShowWindow(window);
  if (crashed) app->explainCrash();
  else app->startAutomatic();

  bool open = !hidden, occluded = false;
  app->setOpen(open);
  bool wanted = false;  // something changed, and the window doesn't show it yet
  int frames = 3;  // ImGui needs a few to settle after every change
  double drawn = 0;
  Uint64 lastPress = 0;
  bool echo = false;
  double focused = 0;    // when the window last had the keyboard
  double noWayBack = 0;  // since when the window is hidden while there is no tray icon
  const bool wayland = !SDL_strcmp(SDL_GetCurrentVideoDriver(), "wayland");
  using Ask = kk::ui::App::Ask;
  while (!app->quit && !gStop) {
    // How long can we sleep? Streams that run are looked at every second, an idle app sleeps.
    const bool visible = open && !occluded && !(SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED);
    const double now = kk::nowSeconds();
    int wait = app->anyRunning() ? 250 : 1000;
    const double pace = app->pace(SDL_GetWindowFlags(window) & SDL_WINDOW_INPUT_FOCUS);
    if (visible && (wanted || app->animating())) wait = std::clamp(static_cast<int>(std::ceil((drawn + pace - now) * 1000)), 0, wait);
    if (visible && frames > 0) wait = 0;
    wait = std::min(wait, app->windowsWait());
    SDL_Event e;
    bool got = wait > 0 ? SDL_WaitEventTimeout(&e, wait) : SDL_PollEvent(&e);
    for (; got; got = SDL_PollEvent(&e)) {
      if (e.type == gWakeEvent) {
        gWakePending = false;
        continue;
      }
      // Some X11 window managers (Openbox, for one) hand SDL every click twice, a few milliseconds
      // apart. No hand is that fast, so the second one is dropped.
      if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
        echo = e.button.timestamp - lastPress < 25'000'000;
        lastPress = e.button.timestamp;
      }
      if (echo && (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN || e.type == SDL_EVENT_MOUSE_BUTTON_UP)) continue;
      if (app->windowEvent(e)) continue;
      ImGui_ImplSDL3_ProcessEvent(&e);
      frames = 3;
      switch (e.type) {
        case SDL_EVENT_QUIT: app->quit = true; break;
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
          if (app->canHide() || app->anyRunning()) app->ask = Ask::Hide;
          else app->quit = true;
          break;
        case SDL_EVENT_WINDOW_FOCUS_LOST: focused = kk::nowSeconds(); break;  // a click on the tray icon can take it away
        case SDL_EVENT_WINDOW_OCCLUDED: occluded = true; break;
        case SDL_EVENT_WINDOW_EXPOSED: occluded = false; break;
        case SDL_EVENT_SYSTEM_THEME_CHANGED: app->themeChanged(); break;
        default: break;
      }
    }
    kk::runPosted();
    const double then = kk::nowSeconds();
    if (SDL_GetWindowFlags(window) & SDL_WINDOW_INPUT_FOCUS) focused = then;
    if (open || app->canHide()) noWayBack = 0;
    else if (noWayBack == 0) noWayBack = then;
    else if (then - noWayBack > 10) app->ask = Ask::Show;  // the bar with the icon went away, or never came
    Ask ask = std::exchange(app->ask, Ask::Nothing);
    if (ask == Ask::Switch) {
      // A click on the icon hides the window when it is in front, and else brings it there. Wayland doesn't
      // tell what is in front and doesn't let us go there, so what can be seen is hidden, and comes back in front.
      const bool seen = open && !occluded && !(SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED);
      ask = seen && app->canHide() && (wayland || then - focused < 0.5) ? Ask::Hide : Ask::Show;
    }
    if (ask == Ask::Hide && app->canHide()) {
      // Really hidden, not minimized: tiling desktops such as Hyprland can't minimize
      app->setOpen(open = false);
      SDL_HideWindow(window);
      app->explainTrayOnce();
    } else if (ask == Ask::Hide) {
      SDL_MinimizeWindow(window);  // no tray here: keep a way back
      app->explainNoTray();
      frames = 3;
    } else if (ask == Ask::Show) {
      // Wayland doesn't let a window come forward by itself, but a new one opens on the workspace in use
      if (open && wayland && !(SDL_GetWindowFlags(window) & SDL_WINDOW_INPUT_FOCUS)) SDL_HideWindow(window);
      open = true, occluded = false, frames = 3;
      SDL_ShowWindow(window);
      SDL_RestoreWindow(window);
      SDL_RaiseWindow(window);
      app->setOpen(true);
    }
    wanted |= app->tick();
    const bool show = open && !occluded && !(SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED);
    app->setShown(show);
    app->drawWindows();
    if (!show) continue;
    const bool due = (wanted || app->animating()) && kk::nowSeconds() - drawn >= pace - 0.001;
    if (frames <= 0 && !due) continue;
    wanted = false;
    if (frames > 0) --frames;
    drawn = kk::nowSeconds();

    ImGui_ImplSDLRenderer3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    app->draw(uiScale());
    if (ImGui::GetIO().WantTextInput || kk::ui::look.settling) frames = std::max(frames, 1);
    ImGui::Render();
    const ImVec2 k = ImGui::GetIO().DisplayFramebufferScale;
    SDL_SetRenderScale(renderer, k.x, k.y);
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
    SDL_RenderClear(renderer);
    ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer);
    SDL_RenderPresent(renderer);
  }

  kk::logf("closing");
  kk::closedNormally();
  SDL_HideWindow(window);
  app.reset();
  kk::setWaker(nullptr);
#ifdef __linux__
  kk::stopGlib();
#endif
  ImGui_ImplSDLRenderer3_Shutdown();
  ImGui_ImplSDL3_Shutdown();
  ImGui::DestroyContext();
  SDL_DestroyRenderer(renderer);
  SDL_DestroyWindow(window);
  SDL_Quit();
  return 0;
}

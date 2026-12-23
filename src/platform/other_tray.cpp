// The tray icon on Windows and macOS, through SDL.
#include <SDL3/SDL.h>

#ifdef _WIN32
#include <windows.h>
#endif

#include "platform/platform.h"
#include "platform/tray.h"

namespace kk {
namespace {

class SdlTray : public Tray {
 public:
  explicit SdlTray(std::function<void(int)> chosen) : chosen_(std::move(chosen)) {}
  ~SdlTray() override {
    if (tray_) SDL_DestroyTray(tray_);
  }

  bool visible() const override { return tray_ != nullptr; }

  void update(const std::vector<TrayItem>& menu, const std::string& tooltip, const std::vector<TrayIcon>& icons) override {
    SDL_Surface* icon = nullptr;
    for (const auto& i : icons)
      if (!icon || i.size == 32) {
        SDL_DestroySurface(icon);
        icon = SDL_CreateSurface(i.size, i.size, SDL_PIXELFORMAT_RGBA32);
        if (!icon) return;
        for (int y = 0; y < i.size; ++y)
          SDL_memcpy(static_cast<Uint8*>(icon->pixels) + y * icon->pitch, &i.rgba[static_cast<size_t>(y * i.size * 4)], static_cast<size_t>(i.size * 4));
      }
    if (!tray_) {
      tray_ = SDL_CreateTray(icon, tooltip.c_str());
      if (tray_) SDL_CreateTrayMenu(tray_);
    } else {
      SDL_SetTrayIcon(tray_, icon);
      SDL_SetTrayTooltip(tray_, tooltip.c_str());
    }
    SDL_DestroySurface(icon);
    if (!tray_) return;

    SDL_TrayMenu* m = SDL_GetTrayMenu(tray_);
    for (SDL_TrayEntry* e : entries_) SDL_RemoveTrayEntry(e);
    entries_.clear();
    items_.clear();
    items_.reserve(menu.size());  // the callbacks point into it
    for (const auto& i : menu) {
      items_.push_back({this, i.id});
      SDL_TrayEntry* e = SDL_InsertTrayEntryAt(m, -1, i.id ? i.label.c_str() : nullptr, SDL_TRAYENTRY_BUTTON);
      if (!e) continue;
      entries_.push_back(e);
      if (!i.id) continue;
      SDL_SetTrayEntryCallback(
          e,
          [](void* p, SDL_TrayEntry*) {
            // Later, not now: the choice changes this very menu
            auto* item = static_cast<Item*>(p);
            post([f = item->tray->chosen_, id = item->id] { f(id); });
          },
          &items_.back());
    }
  }

 private:
  struct Item {
    SdlTray* tray;
    int id;
  };
  std::function<void(int)> chosen_;
  SDL_Tray* tray_ = nullptr;
  std::vector<SDL_TrayEntry*> entries_;
  std::vector<Item> items_;
};

}  // namespace

std::unique_ptr<Tray> makeTray(std::function<void()>, std::function<void(int id)> chosen) {
  return std::make_unique<SdlTray>(std::move(chosen));
}

#ifdef _WIN32
bool claimSingleInstance(std::function<void()> show) {
  static std::function<void()> open;
  open = std::move(show);
  HANDLE event = CreateEventW(nullptr, FALSE, FALSE, L"Local\\com.kreative_kompas.KKCaster");
  if (!event) return true;
  if (GetLastError() == ERROR_ALREADY_EXISTS) {
    AllowSetForegroundWindow(ASFW_ANY);
    SetEvent(event);
    CloseHandle(event);
    return false;
  }
  HANDLE wait = nullptr;
  RegisterWaitForSingleObject(
      &wait, event, [](void*, BOOLEAN) { post([] { open(); }); }, nullptr, INFINITE, WT_EXECUTEDEFAULT);
  return true;
}
#else
bool claimSingleInstance(std::function<void()>) { return true; }  // macOS itself opens an app only once
#endif

void notify(const std::string& title, const std::string& text) {
  SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, title.c_str(), text.c_str(), nullptr);
}

}  // namespace kk

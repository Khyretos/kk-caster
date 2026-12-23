// The window: a list of streams, the form to change one, and the large live view.
#pragma once
#include <SDL3/SDL.h>

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/config.h"
#include "core/stream.h"
#include "platform/tray.h"
#include "ui/view_window.h"
#include "ui/widgets.h"

namespace kk::ui {

class App {
 public:
  App(SDL_Window* window, SDL_Renderer* renderer, std::string dir, Store store, std::string note);
  ~App();

  void startAutomatic();
  void explainCrash();  // instead of startAutomatic
  // Moves the streams along. True when the window should be drawn again.
  bool tick();
  // `shown`: somebody can see the window. Live views and meters only run then.
  void setShown(bool shown);
  void draw(float scale);
  bool animating() const;  // something moves by itself
  // Seconds between two pictures of the window when nobody touches it.
  double pace(bool focused) const { return !viewing_.empty() ? 1.0 / 60 : focused ? 1.0 / 15 : 1.0 / 10; }
  bool anyRunning() const;
  void themeChanged() { themed_ = false; }

  // The tray
  void attachTray(std::unique_ptr<Tray> tray, std::vector<TrayIcon> icons);
  bool canHide() const { return tray_ && tray_->visible(); }
  void trayChosen(int id);
  void explainTrayOnce();
  void explainNoTray();

  // The windows of their own
  bool windowEvent(const SDL_Event& e);  // true when it was for one of those
  void drawWindows();
  int windowsWait() const;  // milliseconds until one of them has to be drawn
  const std::vector<std::unique_ptr<ViewWindow>>& windows() const { return windows_; }

  bool quit = false;
  // What the window has to do next
  enum class Ask { Nothing, Show, Hide, Switch };
  Ask ask = Ask::Nothing;  // Switch: a click on the tray icon
  void setOpen(bool open);  // is it on the desktop, or only in the tray?

 private:
  struct Card {
    std::unique_ptr<Stream> stream;
    SDL_Texture* texture = nullptr;
    int texW = 0, texH = 0;
    bool seen = false;  // inside the visible part of the list
    std::array<float, 96> wave{};
    int waveAt = 0;
    std::optional<ImVec2> menuAt;  // where the right mouse button asked for the menu
  };
  struct Editing {
    StreamConfig c;
    bool isNew = false, advanced = false, focus = true;
    std::string problem;
    std::vector<AudioDevice> devices;
    int size = 0;  // chosen picture size
  };

  void header();
  void actions();
  void cards();
  void card(Card& c, float width);
  void picture(Card& c, ImVec2 a, ImVec2 b);
  void waveform(Card& c, ImVec2 a, ImVec2 b);
  void sparkline(const Stats& s, ImVec2 a, ImVec2 b);
  void cardMenu(Card& c);
  void editor();
  void editorPicture(float label, float field);
  void editorSound(float label, float field);
  void viewer();
  void connectHelp();
  void toast();
  void openOutside(const char* uri);
  bool wantsStart() const;  // is there a stream that starts with the app?
  void colors();
  void chooseTheme(const std::string& name);

  void beginNew(Kind k);
  void leaveView();
  void beginEdit(StreamConfig c, bool isNew);
  void finishEdit(bool start);
  void save();
  void refreshTray();
  void updateViews();
  void takeFrame(Card& c);
  void updateTheme();
  void openWindow(const std::string& id);
  ViewWindow* windowOf(const std::string& id) const;
  void removeCard(size_t i);
  Card* find(const std::string& id);
  std::string freeName(Kind k) const;
  int freePort(Kind k) const;
  void say(std::string text, bool undo = false);

  SDL_Window* window_;
  SDL_Renderer* renderer_;
  std::string dir_;
  Store store_;
  std::vector<std::unique_ptr<Card>> cards_;
  std::vector<std::unique_ptr<ViewWindow>> windows_;
  std::unique_ptr<Tray> tray_;
  std::vector<TrayIcon> trayIcons_;
  std::optional<std::string> trayState_;

  std::optional<Editing> edit_;
  std::string viewing_, helping_, menuFor_;
  bool fullscreen_ = false;
  bool openEditor_ = false, openHelp_ = false, openColors_ = false;

  std::string toast_;
  double toastUntil_ = 0;
  std::optional<StreamConfig> removed_;
  size_t removedFrom_ = 0;
  bool removedWasRunning_ = false;
  bool offerStart_ = false;  // after a crash: a button that starts the streams after all

  Theme theme_;
  bool themed_ = false, shown_ = false, open_ = false;
  float scale_ = 0;
  SDL_Texture* glow_ = nullptr;
  SDL_Texture* logo_ = nullptr;
};

}  // namespace kk::ui

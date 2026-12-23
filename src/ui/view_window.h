// A window of its own with the live picture of one stream. It stays open when the main window is hidden.
#pragma once
#include <SDL3/SDL.h>

#include <string>

#include "core/stream.h"
#include "ui/widgets.h"

struct ImGuiContext;

namespace kk::ui {

class ViewWindow {
 public:
  explicit ViewWindow(std::string stream);
  ~ViewWindow();
  ViewWindow(const ViewWindow&) = delete;
  ViewWindow& operator=(const ViewWindow&) = delete;

  const std::string stream;  // its id
  bool closed = false;       // somebody closed it, or it couldn't open

  SDL_Window* window() const { return window_; }
  ImGuiContext* context() const { return context_; }
  View view() const;  // how large a picture it needs now
  void event(const SDL_Event& e);
  void show(const Frame& f);
  void draw(const Stream& s, const Theme& theme, bool motion);
  int wait() const;  // milliseconds until it wants to be drawn, when nothing happens
  void raise();

 private:
  bool visible() const;
  void contents(const Stream& s);

  SDL_Window* window_ = nullptr;
  SDL_Renderer* renderer_ = nullptr;
  SDL_Texture* texture_ = nullptr;
  int texW_ = 0, texH_ = 0;
  ImGuiContext* context_ = nullptr;
  Look fonts_;  // text is drawn from pictures that belong to one window
  int frames_ = 3;
  bool covered_ = false, moving_ = false;
  double drawn_ = 0, mouseAt_ = 0;
  std::string shown_;  // the words on it, to notice a change
};

// Draws a picture as large as fits, without ImGui's triangles: SDL leaves those black without a graphics card.
void drawPicture(ImDrawList* d, SDL_Renderer* r, SDL_Texture* t, ImVec2 a, ImVec2 b);

// How large a picture a window of this size needs
View viewFor(SDL_Window* w);

}  // namespace kk::ui

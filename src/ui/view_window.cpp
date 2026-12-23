#include "ui/view_window.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "core/log.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlrenderer3.h"
#include "ui/icons.h"

namespace kk::ui {

namespace {

// ImGui works for one window at a time. This lends it to another one.
struct Lend {
  explicit Lend(ImGuiContext* to) { ImGui::SetCurrentContext(to); }
  ~Lend() { ImGui::SetCurrentContext(before), look = kept; }
  ImGuiContext* before = ImGui::GetCurrentContext();
  Look kept = look;
};

float scaleOf(SDL_Window* w) {
  const float s = SDL_GetWindowDisplayScale(w) / SDL_GetWindowPixelDensity(w);
  return s >= 0.5f && s <= 5 ? s : 1.0f;
}

std::string words(const Stream& s) {
  if (s.state() == State::Live) return s.config().name + "    " + rateText(s.stats().kbps) + "    " + std::to_string(static_cast<int>(std::lround(s.stats().fps))) + " fps";
  return s.config().name + "    " + stateName(s.state());
}

}  // namespace

View viewFor(SDL_Window* w) {
  int x = 0, y = 0;
  SDL_GetWindowSizeInPixels(w, &x, &y);
  return x > 1920 || y > 1080 ? View::Full : View::Large;
}

void drawPicture(ImDrawList* d, SDL_Renderer* r, SDL_Texture* t, ImVec2 a, ImVec2 b) {
  struct Job {
    SDL_Renderer* renderer;
    SDL_Texture* texture;
    SDL_FRect to;
  } job{r, t, {}};
  float w = 1, h = 1;
  SDL_GetTextureSize(t, &w, &h);
  const float k = std::min((b.x - a.x) / w, (b.y - a.y) / h);
  job.to = {std::round((a.x + b.x - w * k) / 2), std::round((a.y + b.y - h * k) / 2), std::round(w * k), std::round(h * k)};
  auto draw = [](const ImDrawList*, const ImDrawCmd* c) {
    const Job& j = *static_cast<const Job*>(c->UserCallbackData);
    SDL_SetRenderClipRect(j.renderer, nullptr);
    SDL_RenderTexture(j.renderer, j.texture, nullptr, &j.to);
  };
  d->AddCallback(draw, &job, sizeof job);  // ImGui keeps a copy
  d->AddCallback(ImGui::GetPlatformIO().DrawCallback_ResetRenderState, nullptr);
}

ViewWindow::ViewWindow(std::string id) : stream(std::move(id)) {
  window_ = SDL_CreateWindow("KK Caster", 960, 540, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN);
  renderer_ = window_ ? SDL_CreateRenderer(window_, SDL_GetHint(SDL_HINT_RENDER_DRIVER)) : nullptr;
  if (!renderer_) {
    logf("no window for a stream: %s", SDL_GetError());
    closed = true;
    return;
  }
  // Waiting for the screen here would also hold up the main window. The stream sets the pace.
  SDL_SetRenderVSync(renderer_, 0);
  const float s = scaleOf(window_);
  if (s != 1) SDL_SetWindowSize(window_, static_cast<int>(960 * s), static_cast<int>(540 * s));
  SDL_SetWindowMinimumSize(window_, static_cast<int>(320 * s), static_cast<int>(180 * s));

  context_ = ImGui::CreateContext();
  Lend lend(context_);
  ImGui::GetIO().IniFilename = nullptr;
  ImGui_ImplSDL3_InitForSDLRenderer(window_, renderer_);
  ImGui_ImplSDLRenderer3_Init(renderer_);
  loadFonts();
  fonts_ = look;
  SDL_ShowWindow(window_);
}

ViewWindow::~ViewWindow() {
  if (context_) {
    ImGuiContext* before = ImGui::GetCurrentContext();
    ImGui::SetCurrentContext(context_);
    ImGui_ImplSDLRenderer3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext(context_);
    ImGui::SetCurrentContext(before);
  }
  SDL_DestroyTexture(texture_);
  SDL_DestroyRenderer(renderer_);
  SDL_DestroyWindow(window_);
}

bool ViewWindow::visible() const { return !closed && !covered_ && !(SDL_GetWindowFlags(window_) & SDL_WINDOW_MINIMIZED); }

View ViewWindow::view() const { return visible() ? viewFor(window_) : View::Off; }

void ViewWindow::raise() {
  SDL_RestoreWindow(window_);
  SDL_RaiseWindow(window_);
}

void ViewWindow::event(const SDL_Event& e) {
  {
    Lend lend(context_);
    ImGui_ImplSDL3_ProcessEvent(&e);
  }
  frames_ = 3;
  if (e.type == SDL_EVENT_MOUSE_MOTION || e.type == SDL_EVENT_MOUSE_BUTTON_DOWN) mouseAt_ = nowSeconds();
  if (e.type == SDL_EVENT_WINDOW_MOUSE_LEAVE) mouseAt_ = 0;
  if (e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) closed = true;
  if (e.type == SDL_EVENT_WINDOW_OCCLUDED) covered_ = true;
  if (e.type == SDL_EVENT_WINDOW_EXPOSED) covered_ = false;
}

void ViewWindow::show(const Frame& f) {
  if (closed) return;
  if (!texture_ || texW_ != f.width || texH_ != f.height) {
    SDL_DestroyTexture(texture_);
    texture_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, f.width, f.height);
    texW_ = f.width, texH_ = f.height;
  }
  SDL_UpdateTexture(texture_, nullptr, f.bgra.data(), f.width * 4);
  frames_ = std::max(frames_, 1);
}

int ViewWindow::wait() const {
  if (!visible()) return 1000;
  if (frames_ > 0) return 0;
  return moving_ ? std::clamp(static_cast<int>(std::ceil((drawn_ + 1.0 / 30 - nowSeconds()) * 1000)), 0, 34) : 1000;
}

void ViewWindow::draw(const Stream& s, const Theme& theme, bool motion) {
  if (closed) return;
  if (!s.running() && texture_) {
    SDL_DestroyTexture(texture_);
    texture_ = nullptr, frames_ = 3;
  }
  if (std::string now = words(s) + s.message(); now != shown_) {
    shown_ = std::move(now), frames_ = std::max(frames_, 1);
    SDL_SetWindowTitle(window_, (s.config().name + " - KK Caster").c_str());
  }
  if (!visible() || wait() > 0) return;
  frames_ = std::max(frames_ - 1, 0);
  drawn_ = nowSeconds();

  Lend lend(context_);
  const Look own = fonts_;
  look.regular = own.regular, look.semibold = own.semibold, look.mono = own.mono, look.icons = own.icons, look.glow = 0;
  look.theme = theme, look.scale = scaleOf(window_), look.motion = motion, look.time = drawn_, look.settling = false;
  applyTheme(theme, look.scale);
  ImGui_ImplSDLRenderer3_NewFrame();
  ImGui_ImplSDL3_NewFrame();
  ImGui::NewFrame();
  contents(s);
  ImGui::Render();
  moving_ |= look.settling;
  const ImVec2 k = ImGui::GetIO().DisplayFramebufferScale;
  SDL_SetRenderScale(renderer_, k.x, k.y);
  SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255);
  SDL_RenderClear(renderer_);
  ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer_);
  SDL_RenderPresent(renderer_);
}

void ViewWindow::contents(const Stream& s) {
  const ImGuiViewport* vp = ImGui::GetMainViewport();
  const ImVec2 a = vp->Pos, b{vp->Pos.x + vp->Size.x, vp->Pos.y + vp->Size.y};
  ImGui::SetNextWindowPos(a);
  ImGui::SetNextWindowSize(vp->Size);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
  ImGui::Begin("view", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings);
  ImGui::PopStyleVar(2);
  ImDrawList* d = ImGui::GetWindowDrawList();
  const bool running = s.running();
  if (texture_) {
    drawPicture(d, renderer_, texture_, a, b);
  } else {
    const std::string t = !s.message().empty() ? s.message() : running ? "Waiting for the picture" : "This stream is stopped.";
    const float wide = std::min(textSize(t.c_str(), 16).x, b.x - a.x - px(32)), y = (a.y + b.y) / 2;
    const float beat = running && look.motion ? 0.55f + 0.45f * static_cast<float>(std::sin(look.time * 3.5)) : 1;
    drawIcon(d, {(a.x + b.x) / 2, y - px(16)}, icon::radio, 34, fade(kOrange, beat));
    drawText(d, {(a.x + b.x - wide) / 2, y + px(14)}, t, 16, kWhite, false, b.x - a.x - px(32));
  }

  // The bar shows itself while the mouse moves, and as long as there is nothing else to see
  const bool full = SDL_GetWindowFlags(window_) & SDL_WINDOW_FULLSCREEN;
  const bool near = nowSeconds() - mouseAt_ < 2.5;
  moving_ = near || (running && !texture_ && look.motion);
  bool overBar = false;
  if (near || !texture_) {
    const float h = px(52), size = 36, in = px(8);
    const ImVec2 q{b.x, a.y + h};
    overBar = ImGui::IsMouseHoveringRect(a, q);
    if (overBar && near) mouseAt_ = nowSeconds();  // stays while somebody is about to use it
    d->AddRectFilled(a, q, u32(look.theme.bg2));
    d->AddLine({a.x, q.y}, q, u32(look.theme.line), std::max(1.0f, px(1)));
    const std::string t = words(s);
    drawText(d, {a.x + px(16), a.y + (h - textSize(t.c_str(), 15, true).y) / 2}, t, 15, look.theme.ink, true, b.x - a.x - px(size * 2) - in * 3 - px(16));
    ImGui::SetCursorScreenPos({b.x - px(size) * 2 - in * 2, a.y + in});
    const bool change = iconButton("full", full ? icon::minimize : icon::maximize, full ? "Leave full screen" : "Full screen", size);
    ImGui::SetCursorScreenPos({b.x - px(size) - in, a.y + in});
    if (iconButton("close", icon::x, "Close this window", size)) closed = true;
    if (change) SDL_SetWindowFullscreen(window_, !full);
  }
  if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !overBar) SDL_SetWindowFullscreen(window_, !full);
  if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) full ? void(SDL_SetWindowFullscreen(window_, false)) : void(closed = true);
  ImGui::End();
}

}  // namespace kk::ui

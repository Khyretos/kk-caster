#include "ui/app.h"

#include <glib.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "core/log.h"
#include "icon_64.h"
#include "imgui_internal.h"
#include "ui/icons.h"

namespace kk::ui {
namespace {

const char* kindIcon(Kind k) {
  switch (k) {
    case Kind::SendScreen: return icon::monitor_up;
    case Kind::ReceiveScreen: return icon::monitor_down;
    case Kind::SendSound: return icon::mic;
    default: return icon::volume;
  }
}
const char* kindTitle(Kind k) {
  switch (k) {
    case Kind::SendScreen: return "Send a screen";
    case Kind::ReceiveScreen: return "Receive a screen";
    case Kind::SendSound: return "Send sound";
    default: return "Receive sound";
  }
}
const char* kindName(Kind k) {
  switch (k) {
    case Kind::SendScreen: return "Screen";
    case Kind::ReceiveScreen: return "Screen in";
    case Kind::SendSound: return "Sound";
    default: return "Sound in";
  }
}

std::string timeText(double s) {
  char b[32];
  const long n = static_cast<long>(s);
  if (n >= 3600) std::snprintf(b, sizeof b, "%ld:%02ld:%02ld", n / 3600, n / 60 % 60, n % 60);
  else std::snprintf(b, sizeof b, "%ld:%02ld", n / 60, n % 60);
  return b;
}
std::string soundFormat(const StreamConfig& c) {
  const std::string ch = c.channels == 1 ? "mono" : c.channels == 2 ? "stereo" : std::to_string(c.channels) + " channels";
  return (c.codec == "opus" ? "Opus" : "AAC") + (isSend(c.kind) ? " " + std::to_string(c.audioKbps) + " kbps" : std::string()) + ", " + ch;
}
std::string address(const StreamConfig& c) {
  const std::string port = std::to_string(c.port);
  if (isSend(c.kind)) return "To " + (c.host.empty() ? "nobody yet" : c.host) + ", port " + port + (isVideo(c.kind) ? "" : ", " + soundFormat(c));
  return "On port " + port + (c.host.empty() ? "" : " of " + c.host);
}
std::string details(const StreamConfig& c, const Stream& s) {
  if (c.kind == Kind::ReceiveScreen) return "H.264, waits " + std::to_string(c.delayMs) + " ms for late data";
  if (c.kind == Kind::SendScreen) {
    const std::string size = c.width ? std::to_string(c.width) + " x " + std::to_string(c.height) : "Original size";
    const std::string rate = c.rateControl == "cqp" ? "quality " + std::to_string(c.quality) : rateText(c.videoKbps);
    return size + ", up to " + std::to_string(c.fps) + " fps, " + rate + (s.encoderLabel().empty() ? "" : ", " + s.encoderLabel());
  }
  const std::string own = deviceName(c);
  if (c.kind == Kind::ReceiveSound) {
    if (s.running() && s.sound().missing) return "Plays on " + (s.sound().label.empty() ? "the default" : s.sound().label) + ", the chosen one isn't there";
    return soundFormat(c) + (c.virtualDevice ? ", as microphone " + own : "");
  }
  // Sending sound: which device, and whether someone chose it
  if (c.virtualDevice) return "Records its own speaker " + own;
  const SoundPick& in = s.sound();
  if (s.running() && !in.label.empty()) {
    if (in.missing) return "Records " + in.label + ", the chosen one isn't there";
    return "Records " + in.label + (c.device.empty() ? ", follows the default" : ", chosen");
  }
  return c.device.empty() ? "No device chosen, follows the default" : "Records the device you chose";
}

SDL_Texture* makeGlow(SDL_Renderer* r) {
  constexpr int n = 128;
  std::vector<uint32_t> p(n * n);
  for (int y = 0; y < n; ++y)
    for (int x = 0; x < n; ++x) {
      const float dx = (x - n / 2 + 0.5f) / (n / 2), dy = (y - n / 2 + 0.5f) / (n / 2);
      const float k = std::max(0.0f, 1 - std::sqrt(dx * dx + dy * dy));
      p[y * n + x] = 0x00ffffffu | (static_cast<uint32_t>(k * k * (3 - 2 * k) * 255) << 24);
    }
  SDL_Texture* t = SDL_CreateTexture(r, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, n, n);
  SDL_UpdateTexture(t, nullptr, p.data(), n * 4);
  SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
  return t;
}

const struct {
  const char* label;
  int w, h;
} kSizes[] = {{"Original", 0, 0}, {"720p", 1280, 720}, {"1080p", 1920, 1080}, {"1440p", 2560, 1440}, {"4K", 3840, 2160}, {"Other", -1, -1}};

}  // namespace

App::App(SDL_Window* window, SDL_Renderer* renderer, std::string dir, Store store, std::string note)
    : window_(window), renderer_(renderer), dir_(std::move(dir)), store_(std::move(store)) {
  ImGuiIO& io = ImGui::GetIO();
  io.IniFilename = nullptr;
  io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
  io.ConfigNavCursorVisibleAuto = true;
  loadFonts();
  glow_ = makeGlow(renderer_);
  look.glow = reinterpret_cast<ImTextureID>(glow_);
  if (SDL_Surface* s = SDL_LoadPNG_IO(SDL_IOFromConstMem(icon_64, sizeof icon_64), true)) {
    logo_ = SDL_CreateTextureFromSurface(renderer_, s);
    SDL_DestroySurface(s);
  }
  for (auto& c : store_.streams) {
    cards_.push_back(std::make_unique<Card>());
    cards_.back()->stream = std::make_unique<Stream>(c);
  }
  if (!note.empty()) say(note);
  if (store_.imported) save();
}

App::~App() {
  tray_.reset();
  windows_.clear();
  for (auto& c : cards_) SDL_DestroyTexture(c->texture);
  cards_.clear();
  waitForStops();
  SDL_DestroyTexture(glow_);
  SDL_DestroyTexture(logo_);
}

// Other programs must not use the PipeWire parts that came with ours.
void App::openOutside(const char* uri) {
  std::vector<std::pair<const char*, std::string>> own;
  for (const char* name : {"PIPEWIRE_MODULE_DIR", "SPA_PLUGIN_DIR", "PIPEWIRE_CONFIG_DIR"})
    if (const char* v = g_getenv(name)) own.push_back({name, v}), g_unsetenv(name);
  SDL_OpenURL(uri);
  for (auto& [name, value] : own) g_setenv(name, value.c_str(), TRUE);
}

void App::startAutomatic() {
  if (store_.imported) return;
  for (auto& c : cards_)
    if (c->stream->config().autoStart) c->stream->start();
  refreshTray();
}

bool App::wantsStart() const {
  return std::any_of(cards_.begin(), cards_.end(), [](auto& c) { return c->stream->config().autoStart; });
}

void App::explainCrash() {
  const bool offer = wantsStart();
  say(offer ? "KK Caster crashed last time, so your streams didn't start by themselves." : "KK Caster crashed last time.");
  offerStart_ = offer;
}

void App::save() {
  store_.streams.clear();
  for (auto& c : cards_) store_.streams.push_back(c->stream->config());
  if (!saveStore(dir_, store_)) say("The settings can't be saved. Is the disk full?");
}

void App::say(std::string text, bool undo) {
  toast_ = std::move(text);
  toastUntil_ = nowSeconds() + (undo ? 9 : 6);
  if (!undo) removed_.reset();
  offerStart_ = false;
}

App::Card* App::find(const std::string& id) {
  for (auto& c : cards_)
    if (!id.empty() && c->stream->config().id == id) return c.get();
  return nullptr;
}

bool App::anyRunning() const {
  return std::any_of(cards_.begin(), cards_.end(), [](auto& c) { return c->stream->running(); });
}

bool App::animating() const {
  if (!store_.settings.motion) return false;
  return std::any_of(cards_.begin(), cards_.end(), [](auto& c) {
    const State s = c->stream->state();
    return s == State::Live || s == State::Starting || s == State::Asking || s == State::Retrying;
  });
}

bool App::tick() {
  bool changed = false, dirty = false;
  for (auto& c : cards_) {
    if (c->stream->tick()) {
      changed = true;
      if (!isVideo(c->stream->config().kind)) c->wave[c->waveAt++ % c->wave.size()] = static_cast<float>(c->stream->stats().level);
    }
    dirty |= c->stream->takeDirty();
  }
  if (dirty) save();
  refreshTray();
  if (offerStart_ && anyRunning()) offerStart_ = false, toast_.clear(), changed = true;
  if (!toast_.empty() && !offerStart_ && nowSeconds() > toastUntil_) toast_.clear(), removed_.reset(), changed = true;
  return changed;
}

void App::setShown(bool shown) {
  shown_ = shown;
  updateViews();
}

void App::updateViews() {
  for (auto& c : cards_) {
    const auto& cfg = c->stream->config();
    c->stream->setMeter(shown_ && c->seen);
    if (!isVideo(cfg.kind)) continue;
    View v = !shown_ ? View::Off : cfg.id == viewing_ ? viewFor(window_) : c->seen && viewing_.empty() ? View::Small : View::Off;
    if (const ViewWindow* w = windowOf(cfg.id)) v = std::max(v, w->view());
    c->stream->setView(v);
  }
}

ViewWindow* App::windowOf(const std::string& id) const {
  for (auto& w : windows_)
    if (w->stream == id) return w.get();
  return nullptr;
}

void App::openWindow(const std::string& id) {
  if (ViewWindow* w = windowOf(id)) return w->raise();
  auto w = std::make_unique<ViewWindow>(id);
  if (w->closed) return say("The window can't be opened.");
  windows_.push_back(std::move(w));
}

bool App::windowEvent(const SDL_Event& e) {
  const SDL_Window* to = windows_.empty() ? nullptr : SDL_GetWindowFromEvent(&e);
  for (auto& w : windows_)
    if (to && w->window() == to) return w->event(e), true;
  return false;
}

int App::windowsWait() const {
  int wait = 1000;
  for (auto& w : windows_) wait = std::min(wait, w->wait());
  return wait;
}

void App::drawWindows() {
  if (windows_.empty()) return;
  updateTheme();
  for (auto& w : windows_) {
    Card* c = find(w->stream);
    if (!c) w->closed = true;
    else takeFrame(*c), w->draw(*c->stream, theme_, store_.settings.motion);
  }
  windows_.erase(std::remove_if(windows_.begin(), windows_.end(), [](auto& w) { return w->closed; }), windows_.end());
}

// The newest picture goes to every place where people see it
void App::takeFrame(Card& c) {
  Frame f;
  if (!c.stream->running() && c.texture) {
    SDL_DestroyTexture(c.texture);
    c.texture = nullptr;
  }
  if (!c.stream->takeFrame(f) || f.width <= 0) return;
  if (ViewWindow* w = windowOf(c.stream->config().id)) w->show(f);
  if (!shown_) return;
  if (!c.texture || c.texW != f.width || c.texH != f.height) {
    SDL_DestroyTexture(c.texture);
    c.texture = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, f.width, f.height);
    c.texW = f.width, c.texH = f.height;
  }
  SDL_UpdateTexture(c.texture, nullptr, f.bgra.data(), f.width * 4);
}

// ---- The tray ----------------------------------------------------------------------

void App::attachTray(std::unique_ptr<Tray> tray, std::vector<TrayIcon> icons) {
  tray_ = std::move(tray);
  trayIcons_ = std::move(icons);
  refreshTray();
}

namespace {
const Kind kKinds[] = {Kind::SendScreen, Kind::SendSound, Kind::ReceiveScreen, Kind::ReceiveSound};
}

void App::refreshTray() {
  if (!tray_) return;
  std::string state = open_ ? "open;" : "hidden;";
  int live = 0;
  for (auto& c : cards_) {
    const State s = c->stream->state();
    live += s == State::Live;
    state += c->stream->config().id + c->stream->config().name + std::to_string(static_cast<int>(s)) + ";";
  }
  if (trayState_ == state) return;
  trayState_ = state;
  std::vector<TrayItem> menu{{1, "Open KK Caster"}};
  if (open_) menu.push_back({3, "Hide window"});
  menu.push_back({});
  for (int i = 0; i < 4; ++i) menu.push_back({10 + i, std::string(kindTitle(kKinds[i]))});
  menu.push_back({});
  std::string tip = live == 0 ? "Nothing is streaming" : live == 1 ? "1 stream is live" : std::to_string(live) + " streams are live";
  for (size_t i = 0; i < cards_.size(); ++i) {
    const Stream& s = *cards_[i]->stream;
    menu.push_back({100 + static_cast<int>(i), (s.running() ? "Stop " : "Start ") + s.config().name});
    if (s.running()) tip += "\n" + s.config().name + ": " + stateName(s.state());
  }
  if (!cards_.empty()) menu.push_back({});
  menu.push_back({2, "Quit"});
  std::vector<TrayIcon> icons = trayIcons_;
  if (live > 0)
    for (auto& i : icons) {  // an orange light in the corner
      const float r = i.size * 0.20f, c = i.size - r - 0.5f;
      for (int y = 0; y < i.size; ++y)
        for (int x = 0; x < i.size; ++x) {
          const float dist = std::hypot(x + 0.5f - c, y + 0.5f - c);
          auto* p = &i.rgba[(y * i.size + x) * 4];
          auto put = [&](const ImVec4& col, float a) {
            p[0] = static_cast<unsigned char>(col.x * 255 * a + p[0] * (1 - a)), p[1] = static_cast<unsigned char>(col.y * 255 * a + p[1] * (1 - a));
            p[2] = static_cast<unsigned char>(col.z * 255 * a + p[2] * (1 - a)), p[3] = static_cast<unsigned char>(255 * a + p[3] * (1 - a));
          };
          put(kBlack, std::clamp(r + 1.5f - dist, 0.0f, 1.0f));
          put(kOrange, std::clamp(r - dist + 0.5f, 0.0f, 1.0f));
        }
    }
  tray_->update(menu, tip, icons);
}

void App::trayChosen(int id) {
  if (id == 1) ask = Ask::Show;
  if (id == 2) quit = true;
  if (id == 3) ask = Ask::Hide;
  if (id >= 10 && id < 14) {
    ask = Ask::Show;
    if (!edit_) leaveView(), beginNew(kKinds[id - 10]);  // else someone is still filling in a form
  }
  if (id >= 100 && id - 100 < static_cast<int>(cards_.size())) {
    Stream& s = *cards_[id - 100]->stream;
    s.running() ? s.stop() : s.start();
    refreshTray();
  }
}

void App::explainTrayOnce() {
  if (store_.settings.trayHintShown) return;
  store_.settings.trayHintShown = true;
  save();
  notify("KK Caster keeps running", std::string(anyRunning() ? "Your streams go on. " : "") + "Click the icon next to the clock to open it again.");
}

void App::explainNoTray() { say("This desktop shows no tray icon, so the window can only be minimized."); }

void App::setOpen(bool open) {
  if (open_ == open) return;
  open_ = open;
  if (!open && fullscreen_) leaveView();
  refreshTray();
}

// ---- The window --------------------------------------------------------------------

void App::updateTheme() {
  if (themed_) return;
  theme_ = makeTheme(store_.settings.theme, SDL_GetSystemTheme() != SDL_SYSTEM_THEME_LIGHT, store_.settings.own);
  themed_ = true, scale_ = 0;
}

void App::draw(float scale) {
  updateTheme();
  if (scale != scale_) applyTheme(theme_, scale), scale_ = scale;
  look.theme = theme_, look.scale = scale, look.motion = store_.settings.motion, look.time = nowSeconds(), look.settling = false;
  for (auto& c : cards_) takeFrame(*c);

  const ImGuiViewport* vp = ImGui::GetMainViewport();
  ImDrawList* bg = ImGui::GetBackgroundDrawList();
  bg->AddRectFilled(vp->Pos, {vp->Pos.x + vp->Size.x, vp->Pos.y + vp->Size.y}, u32(theme_.bg));
  // The designer's light behind the page. It drifts while something is live.
  const bool live = std::any_of(cards_.begin(), cards_.end(), [](auto& c) { return c->stream->state() == State::Live; });
  const float drift = live && look.motion ? static_cast<float>(look.time * 0.35) : 0;
  const float k = theme_.shine;
  drawGlow(bg, {vp->Pos.x + vp->Size.x * (0.84f + 0.05f * std::sin(drift)), vp->Pos.y + vp->Size.y * 0.02f}, px(430), fade(theme_.glow, 0.26f * k));
  drawGlow(bg, {vp->Pos.x + vp->Size.x * (0.02f + 0.04f * std::cos(drift * 0.8f)), vp->Pos.y + vp->Size.y}, px(400), fade(theme_.dark ? kPink : kOrange, 0.17f * k));
  drawGlow(bg, {vp->Pos.x + vp->Size.x * (0.55f + 0.05f * std::cos(drift * 1.2f)), vp->Pos.y + vp->Size.y * 1.05f}, px(330), fade(kOrange, 0.14f * k));

  ImGui::SetNextWindowPos(vp->Pos);
  ImGui::SetNextWindowSize(vp->Size);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(20), px(14)));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
  ImGui::Begin("main", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoSavedSettings);
  ImGui::PopStyleVar(3);
  if (!viewing_.empty() && !find(viewing_)) viewing_.clear();
  if (viewing_.empty()) {
    header();
    actions();
    cards();
  } else {
    viewer();
  }
  if (openEditor_) ImGui::OpenPopup("editor"), openEditor_ = false;
  if (openHelp_) ImGui::OpenPopup("help"), openHelp_ = false;
  if (openColors_) ImGui::OpenPopup("colors"), openColors_ = false;
  editor();
  connectHelp();
  colors();
  ImGui::End();
  toast();
  updateViews();
}

void App::header() {
  const float h = px(40);
  const ImVec2 p = ImGui::GetCursorScreenPos();
  ImDrawList* d = ImGui::GetWindowDrawList();
  const ImGuiViewport* vp = ImGui::GetMainViewport();
  const float band = p.y + h + px(12);
  d->AddRectFilled(vp->Pos, {vp->Pos.x + vp->Size.x, band}, u32(fade(theme_.bg2, 0.72f)));
  d->AddRectFilled({vp->Pos.x, band - std::max(1.0f, px(1))}, {vp->Pos.x + vp->Size.x, band}, u32(theme_.line));
  if (logo_) d->AddImage(reinterpret_cast<ImTextureID>(logo_), {p.x, p.y + px(2)}, {p.x + px(36), p.y + px(38)});
  drawText(d, {p.x + px(48), p.y + (h - textSize("K", 21, true).y) / 2}, "KK Caster", 21, theme_.ink, true);

  int live = 0;
  for (auto& c : cards_) live += c->stream->state() == State::Live;
  const float right = p.x + ImGui::GetContentRegionAvail().x;
  ImGui::SetCursorScreenPos({right - h, p.y});
  if (iconButton("quit", icon::power, "Stop everything and quit", 40)) quit = true;
  ImGui::SetCursorScreenPos({right - 2 * h - px(8), p.y});
  if (iconButton("hide", icon::minus, canHide() ? "Hide the window. The icon next to the clock brings it back." : "Minimize", 40)) ask = Ask::Hide;
  ImGui::SetCursorScreenPos({right - 3 * h - 2 * px(8), p.y});
  if (iconButton("theme", icon::sun_moon, "Look of the window", 40)) ImGui::OpenPopup("themes");
  {
    const std::string t = live ? std::to_string(live) + " live" : "Nothing live";
    const ImVec2 ts = textSize(t.c_str(), 14, true);
    const float w = ts.x + px(42), y = p.y + px(5), hh = px(30);
    const float x = p.x + px(48) + textSize("KK Caster", 21, true).x + px(16);
    d->AddRectFilled({x, y}, {x + w, y + hh}, u32(theme_.surface), hh / 2);
    d->AddRect({x, y}, {x + w, y + hh}, u32(theme_.line), hh / 2, std::max(1.0f, px(1)));
    const float beat = look.motion ? 0.5f + 0.5f * std::sin(static_cast<float>(look.time) * 3.6f) : 1;
    if (live) {
      drawGlow(d, {x + px(17), y + hh / 2}, px(9 + 7 * beat), fade(theme_.dark ? theme_.live : theme_.glow, 0.9f));
      d->AddCircleFilled({x + px(17), y + hh / 2}, px(4.5f), u32(theme_.live));
    } else {
      d->AddCircle({x + px(17), y + hh / 2}, px(4), u32(theme_.ink2), 0, px(1.5f));
    }
    drawText(d, {x + px(28), y + (hh - ts.y) / 2}, t, 14, theme_.ink, true);
  }
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(8), px(8)));
  ImGui::SetNextWindowPos({right, band + px(6)}, ImGuiCond_Always, {1, 0});
  if (ImGui::BeginPopup("themes")) {
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, px(2)));
    const std::pair<const char*, const char*> names[] = {
        {"system", "Same as the system"}, {"kompas-dark", "Kompas dark"}, {"dark", "Dark"}, {"kompas-light", "Kompas light"}, {"light", "Light"}, {"own", "My own colours"}};
    for (auto& [id, label] : names)
      if (menuItem(nullptr, label, store_.settings.theme == id)) {
        if (std::string(id) == "own") openColors_ = true;
        chooseTheme(id);
      }
    ImGui::Separator();
    if (menuItem(nullptr, "Movement", store_.settings.motion)) store_.settings.motion = !store_.settings.motion, save();
    if (menuItem(icon::folder_open, "Open the log folder")) {
      gchar* uri = g_filename_to_uri(dir_.c_str(), nullptr, nullptr);
      if (uri) openOutside(uri);
      g_free(uri);
    }
    ImGui::PopStyleVar();
    ImGui::EndPopup();
  }
  ImGui::PopStyleVar();
  ImGui::SetCursorScreenPos({p.x, band + px(16)});
}

void App::actions() {
  const ImVec2 p = ImGui::GetCursorScreenPos();
  const float gap = px(12), all = ImGui::GetContentRegionAvail().x, w = (all - 3 * gap) / 4;
  for (int i = 0; i < 4; ++i) {
    const float x0 = IM_ROUND(p.x + i * (w + gap)), x1 = IM_ROUND(p.x + i * (w + gap) + w);
    ImGui::SetCursorScreenPos({x0, p.y});
    if (button(kindTitle(kKinds[i]), kindIcon(kKinds[i]), kindTitle(kKinds[i]), {x1 - x0, px(48)}, Style::Plain)) beginNew(kKinds[i]);
  }
  ImGui::SetCursorScreenPos({p.x, p.y + px(48 + 16)});
}

void App::cards() {
  // The list reaches the edges of the window, so the light around the cards isn't cut off.
  const float edge = px(20);
  const ImVec2 at = ImGui::GetCursorScreenPos(), room = ImGui::GetContentRegionAvail();
  ImGui::SetCursorScreenPos({at.x - edge, at.y - px(8)});
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(edge, px(10)));
  ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, px(10));
  ImGui::BeginChild("list", {room.x + 2 * edge, room.y + px(8) + px(14)}, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoBackground);
  ImGui::PopStyleVar(2);
  const float w = room.x;
  if (cards_.empty()) {
    const ImVec2 a = ImGui::GetCursorScreenPos(), b{a.x + w, a.y + px(230)};
    ImDrawList* d = ImGui::GetWindowDrawList();
    d->AddRectFilled(a, b, u32(theme_.bg2), px(16));
    d->AddRect(a, b, u32(theme_.line), px(16), std::max(1.0f, px(1)));
    const float cx = (a.x + b.x) / 2;
    drawGlow(d, {cx, a.y + px(74)}, px(90), fade(theme_.glow, 0.25f));
    drawIcon(d, {cx, a.y + px(74)}, icon::radio, 46, theme_.mark);
    const char *l1 = "Nothing here yet", *l2 = "Choose above what you want to send or receive.";
    drawText(d, {cx - textSize(l1, 20, true).x / 2, a.y + px(124)}, l1, 20, theme_.ink, true);
    drawText(d, {cx - textSize(l2, 15).x / 2, a.y + px(158)}, l2, 15, theme_.ink2);
    ImGui::Dummy({w, px(230)});
  }
  for (size_t i = 0; i < cards_.size(); ++i) {
    ImGui::PushID(cards_[i]->stream->config().id.c_str());
    card(*cards_[i], w);
    ImGui::PopID();
  }
  if (!menuFor_.empty()) {  // chosen from a card's menu; the list must not change while it is drawn
    for (size_t i = 0; i < cards_.size(); ++i)
      if (cards_[i]->stream->config().id == menuFor_) {
        removeCard(i);
        break;
      }
    menuFor_.clear();
  }
  ImGui::EndChild();
}

void App::card(Card& c, float w) {
  Stream& s = *c.stream;
  const StreamConfig& cfg = s.config();
  const Theme& t = theme_;
  const State state = s.state();
  const bool live = state == State::Live, bad = state == State::Failed || state == State::Retrying;
  const float h = px(126), pad = px(13);
  const ImVec2 a = ImGui::GetCursorScreenPos(), b{IM_ROUND(a.x + w), a.y + h};
  c.seen = ImGui::IsRectVisible(a, b);
  ImDrawList* d = ImGui::GetWindowDrawList();
  const bool hovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && ImGui::IsMouseHoveringRect(a, b);
  const float k = ease(ImGui::GetID("card"), hovered), lit = ease(ImGui::GetID("lit"), live, 0.4f);

  if (lit > 0) glowBox(d, a, b, px(16), t.glow, 0.42f * lit);
  d->AddRectFilled(a, b, u32(t.bg2), px(16));
  d->PushClipRect(a, b, true);
  if (k > 0) {
    const ImVec2 m = ImGui::GetIO().MousePos;
    drawGlow(d, {std::clamp(m.x, a.x, b.x), std::clamp(m.y, a.y, b.y)}, px(230), fade(theme_.glow, 0.16f * k));
  }
  d->PopClipRect();
  d->AddRect(a, b, u32(mix(t.live, t.line, lit)), px(16), std::max(1.0f, px(1)));

  // Left: what goes through it
  const float boxH = h - 2 * pad, boxW = IM_ROUND(boxH * 16 / 9);
  const ImVec2 v0{a.x + pad, a.y + pad}, v1{v0.x + boxW, v0.y + boxH};
  if (isVideo(cfg.kind)) picture(c, v0, v1);
  else waveform(c, v0, v1);

  // Right: numbers and buttons, in columns that line up on every card
  const float bs = 36, bg = px(6), buttonsW = px(100) + 3 * (px(bs) + bg);
  const float bx = b.x - pad - buttonsW, right = b.x - pad;
  const float tx = v1.x + px(16), textW = bx - tx - px(14);

  // Middle: name, state, where it goes, how
  const float dotX = tx + px(6), l1 = a.y + pad + px(1);
  drawText(d, {tx, l1}, cfg.name, 18, t.ink, true, textW);
  const float l2 = l1 + px(27), cy = l2 + textSize("X", 14).y / 2;
  if (live || state == State::Starting || state == State::Asking || state == State::Retrying) {
    const float beat = look.motion ? 0.5f + 0.5f * std::sin(static_cast<float>(look.time) * 3.6f) : 1;
    drawGlow(d, {dotX, cy}, px(9 + 8 * beat), fade(t.dark ? t.live : t.glow, live ? 0.95f : 0.5f));
    d->AddCircleFilled({dotX, cy}, px(4.5f), u32(t.live));
  } else if (state == State::Failed) {
    drawIcon(d, {dotX, cy}, icon::triangle_alert, 15, t.mark);
  } else {
    d->AddCircle({dotX, cy}, px(4), u32(t.ink2), 0, px(1.5f));
  }
  std::string line2 = stateName(state);
  if (live) line2 += " for " + timeText(s.stats().seconds);
  drawText(d, {tx + px(19), l2}, line2, 14, t.ink, true, textW - px(19));
  const float l3 = l2 + px(25), l4 = l3 + px(21);
  const bool tell = !s.message().empty();
  const std::string third = tell ? s.message() : address(cfg), fourth = tell ? address(cfg) : details(cfg, s);
  drawText(d, {tx, l3}, third, 14, tell && bad ? t.ink : t.ink2, false, textW);
  drawText(d, {tx, l4}, fourth, 14, t.ink2, false, textW);
  // What didn't fit can still be read
  const bool cut = textSize(cfg.name.c_str(), 18, true).x > textW || textSize(third.c_str(), 14).x > textW || textSize(fourth.c_str(), 14).x > textW;
  if (cut && ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect({tx, l1}, {tx + textW, b.y - pad}))
    ImGui::SetTooltip("%s\n%s\n%s", cfg.name.c_str(), third.c_str(), fourth.c_str());

  // Numbers
  const float ny = a.y + pad;
  if (live) {
    const std::string rate = rateText(s.stats().kbps);
    drawText(d, {bx, ny + px(1)}, rate, 17, t.ink, false, 0, look.mono);
    std::string extra;
    if (isVideo(cfg.kind)) extra = std::to_string(static_cast<int>(std::lround(s.stats().fps))) + " fps";
    if (!isSend(cfg.kind) && s.stats().lost > 0) extra = std::to_string(s.stats().lost) + " lost";
    if (!extra.empty()) {
      const float ew = textSize(extra.c_str(), 14, false, look.mono).x;
      drawText(d, {right - ew, ny + px(4)}, extra, 14, t.ink2, false, 0, look.mono);
    }
    sparkline(s.stats(), {bx, ny + px(27)}, {right, b.y - pad - px(bs) - px(9)});
  } else {
    drawText(d, {bx, ny + px(4)}, kindName(cfg.kind), 14, t.ink2);
    if (cfg.autoStart) {
      const char* x = "Starts with the app";
      drawText(d, {right - textSize(x, 14).x, ny + px(4)}, x, 14, t.ink2);
    }
  }

  // Buttons
  const float by = b.y - pad - px(bs);
  ImGui::SetCursorScreenPos({bx, by});
  if (button("run", s.running() ? icon::square : icon::play, s.running() ? "Stop" : "Start", {px(100), px(bs)}, s.running() ? Style::Plain : Style::Primary)) {
    s.running() ? s.stop() : s.start();
    c.wave.fill(0);
  }
  ImGui::SetCursorScreenPos({bx + px(100) + bg, by});
  if (isVideo(cfg.kind)) {
    if (iconButton("view", icon::eye, "Look at it large", bs)) viewing_ = cfg.id;
  } else {
    bool on = cfg.autoStart;
    if (iconButton("auto", icon::zap, on ? "Starts with the app" : "Doesn't start with the app", bs, on)) {
      s.setAutoStart(!on);
      save();
    }
  }
  ImGui::SetCursorScreenPos({bx + px(100) + 2 * bg + px(bs), by});
  if (iconButton("edit", icon::pencil, "Change", bs)) beginEdit(cfg, false);
  ImGui::SetCursorScreenPos({bx + px(100) + 3 * bg + 2 * px(bs), by});
  if (iconButton("more", icon::ellipsis, "More", bs)) c.menuAt.reset(), ImGui::OpenPopup("menu");
  if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) c.menuAt = ImGui::GetIO().MousePos, ImGui::OpenPopup("menu");
  const ImGuiViewport* vp = ImGui::GetMainViewport();
  const float tall = px(16) + px(40) * (cfg.kind == Kind::SendScreen ? 8 : cfg.kind == Kind::ReceiveScreen ? 6 : cfg.kind == Kind::SendSound ? 5 : 4), last = vp->Pos.y + vp->Size.y - tall - px(8);
  float top = c.menuAt ? c.menuAt->y : by + px(bs) + px(4);
  if (top > last) top = c.menuAt ? last : by - px(4) - tall;  // no room below
  ImGui::SetNextWindowPos({c.menuAt ? c.menuAt->x : right, std::max(top, vp->Pos.y + px(8))}, ImGuiCond_Always, {c.menuAt && c.menuAt->x < right - px(260) ? 0.0f : 1.0f, 0});
  cardMenu(c);

  ImGui::SetCursorScreenPos(a);
  ImGui::Dummy({w, h + px(4)});
}

void App::cardMenu(Card& c) {
  Stream& s = *c.stream;
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(8), px(8)));
  if (ImGui::BeginPopup("menu")) {
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, px(2)));
    if (menuItem(icon::pencil, "Change")) beginEdit(s.config(), false);
    if (isVideo(s.config().kind) && menuItem(icon::eye, "Look at it large")) viewing_ = s.config().id;
    if (isVideo(s.config().kind) && menuItem(icon::picture_in_picture, "Open in its own window")) openWindow(s.config().id);
    if (isSend(s.config().kind) && menuItem(icon::info, "How to receive this")) helping_ = s.config().id, openHelp_ = true;
    if (menuItem(icon::zap, "Start with the app", s.config().autoStart)) s.setAutoStart(!s.config().autoStart), save();
    if (menuItem(icon::copy, "Make a copy")) {
      StreamConfig n = s.config();
      n.id = newId();
      // The names other programs see have to be free as well
      auto taken = [&](const std::string& name) {
        return std::any_of(cards_.begin(), cards_.end(), [&](auto& c) { return c->stream->config().name == name || deviceName(c->stream->config()) == safeName(name); });
      };
      auto copyOf = [&](const std::string& name, const char* gap) {
        std::string free = name + gap + "copy";
        for (int i = 2; taken(free); ++i) free = name + gap + "copy" + gap + std::to_string(i);
        return free;
      };
      n.name = copyOf(n.name, " ");
      if (!n.virtualName.empty()) n.virtualName = copyOf(n.virtualName, "-");
      n.port = freePort(n.kind);
      n.restoreToken.clear();
      n.autoStart = false;
      beginEdit(std::move(n), true);
    }
    if (s.config().kind == Kind::SendScreen && menuItem(icon::monitor_up, "Choose another screen")) {
      s.stop();
      s.forgetScreen();
      s.start();
    }
    if (menuItem(icon::trash, "Remove")) menuFor_ = s.config().id;
    ImGui::PopStyleVar();
    ImGui::EndPopup();
  }
  ImGui::PopStyleVar();
}

void App::removeCard(size_t i) {
  Card& c = *cards_[i];
  removedWasRunning_ = c.stream->running();
  StreamConfig cfg = c.stream->config();
  SDL_DestroyTexture(c.texture);
  cards_.erase(cards_.begin() + static_cast<ptrdiff_t>(i));
  removedFrom_ = i;
  save();
  say(cfg.name + " is removed.", true);
  removed_ = std::move(cfg);
}

void App::picture(Card& c, ImVec2 a, ImVec2 b) {
  ImDrawList* d = ImGui::GetWindowDrawList();
  const float r = px(9);
  d->AddRectFilled(a, b, u32(theme_.dark ? mix(ImVec4{0, 0, 0, 1}, theme_.bg, 0.4f) : mix(kBlack, kWhite, 0.08f)), r);
  const ImVec2 mid{(a.x + b.x) / 2, (a.y + b.y) / 2};
  if (c.texture) {
    const float in = std::max(1.0f, px(1));  // inside the border
    d->AddImageRounded(reinterpret_cast<ImTextureID>(c.texture), {a.x + in, a.y + in}, {b.x - in, b.y - in}, {0, 0}, {1, 1}, IM_COL32_WHITE, r - in);
  } else {
    drawIcon(d, mid, kindIcon(c.stream->config().kind), 34, theme_.mark);
  }
  d->AddRect(a, b, u32(theme_.line), r, std::max(1.0f, px(1)));
  if (!c.texture) return;
  ImGui::SetCursorScreenPos(a);
  if (ImGui::InvisibleButton("picture", {b.x - a.x, b.y - a.y})) viewing_ = c.stream->config().id;
  if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
  if (const float k = ease(ImGui::GetItemID(), ImGui::IsItemHovered()); k > 0) {
    d->AddRectFilled(a, b, u32(fade(kBlack, 0.55f * k)), r);
    drawIcon(d, mid, icon::maximize, 26, fade(kWhite, k));
  }
}

void App::waveform(Card& c, ImVec2 a, ImVec2 b) {
  ImDrawList* d = ImGui::GetWindowDrawList();
  const float r = px(9);
  d->AddRectFilled(a, b, u32(theme_.dark ? mix(ImVec4{0, 0, 0, 1}, theme_.bg, 0.4f) : mix(kBlack, kWhite, 0.06f)), r);
  const State st = c.stream->state();
  const float mid = (a.y + b.y) / 2;
  if (st == State::Live) {
    const float step = px(6), bar = px(3), maxH = (b.y - a.y) / 2 - px(9);
    const int n = static_cast<int>((b.x - a.x - px(16)) / step);
    for (int i = 0; i < n; ++i) {
      const int at = c.waveAt - 1 - i;
      const float v = at < 0 ? 0 : c.wave[static_cast<size_t>(at) % c.wave.size()];
      const float x = IM_ROUND(b.x - px(8) - bar - i * step), h = std::max(bar / 2, IM_ROUND(v * maxH));
      const float age = 1.0f - 0.65f * static_cast<float>(i) / static_cast<float>(n);
      d->AddRectFilled({x, mid - h}, {x + bar, mid + h}, u32(mix(theme_.live, theme_.dark ? fade(theme_.live, 0) : mix(kBlack, kWhite, 0.45f), age)), bar / 2);
    }
  } else {
    drawIcon(d, {(a.x + b.x) / 2, mid}, kindIcon(c.stream->config().kind), 34, theme_.mark);
  }
  d->AddRect(a, b, u32(theme_.line), r, std::max(1.0f, px(1)));
}

void App::sparkline(const Stats& s, ImVec2 a, ImVec2 b) {
  if (s.history.size() < 2 || b.y - a.y < px(6)) return;
  ImDrawList* d = ImGui::GetWindowDrawList();
  const float top = *std::max_element(s.history.begin(), s.history.end()) * 1.15f + 1;
  std::vector<ImVec2> pts;
  const float dx = (b.x - a.x) / 59;
  for (size_t i = 0; i < s.history.size(); ++i)
    pts.push_back({b.x - dx * static_cast<float>(s.history.size() - 1 - i), b.y - (b.y - a.y) * s.history[i] / top});
  const ImDrawFlags smooth = d->Flags;
  d->Flags &= ~ImDrawFlags_AAFill;  // smooth edges would show as lines between the parts
  for (size_t i = 1; i < pts.size(); ++i)
    d->AddQuadFilled(pts[i - 1], pts[i], {pts[i].x, b.y}, {pts[i - 1].x, b.y}, u32(fade(theme_.dark ? theme_.live : kBlack, theme_.dark ? 0.20f : 0.08f)));
  d->Flags = smooth;
  d->AddPolyline(pts.data(), static_cast<int>(pts.size()), u32(theme_.live), px(1.6f));
  d->AddCircleFilled(pts.back(), px(2.6f), u32(theme_.live));
}

// ---- Large view ---------------------------------------------------------------------

void App::viewer() {
  Card* c = find(viewing_);
  if (!c) return;
  Stream& s = *c->stream;
  ImDrawList* d = ImGui::GetWindowDrawList();
  const ImVec2 p = ImGui::GetCursorScreenPos(), all = ImGui::GetContentRegionAvail();
  const float h = px(40);
  bool close = false;
  if (!fullscreen_) {
    ImGui::SetCursorScreenPos(p);
    if (button("back", icon::x, "Close", {px(110), h})) close = true;
    std::string t = s.config().name;
    if (s.state() == State::Live) t += "    " + rateText(s.stats().kbps) + "    " + std::to_string(static_cast<int>(std::lround(s.stats().fps))) + " fps";
    const ImVec2 ts = textSize(t.c_str(), 16, true);
    drawText(d, {p.x + (all.x - ts.x) / 2, p.y + (h - ts.y) / 2}, t, 16, theme_.ink, true, all.x - px(390));
    ImGui::SetCursorScreenPos({p.x + all.x - px(140), p.y});
    if (button("full", icon::maximize, "Full screen", {px(140), h})) fullscreen_ = true, SDL_SetWindowFullscreen(window_, true);
    ImGui::SetCursorScreenPos({p.x + all.x - px(190), p.y});
    if (iconButton("own", icon::picture_in_picture, "Open in its own window", 40)) openWindow(viewing_), close = true;
  }
  const ImGuiViewport* vp = ImGui::GetMainViewport();
  ImVec2 a = fullscreen_ ? vp->Pos : ImVec2{p.x, p.y + h + px(14)};
  ImVec2 b = fullscreen_ ? ImVec2{vp->Pos.x + vp->Size.x, vp->Pos.y + vp->Size.y} : ImVec2{p.x + all.x, p.y + all.y};
  if (fullscreen_) d = ImGui::GetForegroundDrawList();
  d->AddRectFilled(a, b, IM_COL32_BLACK, fullscreen_ ? 0 : px(12));
  if (c->texture) {
    drawPicture(d, renderer_, c->texture, a, b);
  } else {
    const std::string t = !s.message().empty() ? s.message() : s.state() == State::Stopped ? "This stream is stopped." : "Waiting for the picture";
    const ImVec2 ts = textSize(t.c_str(), 17);
    drawText(d, {(a.x + b.x - ts.x) / 2, (a.y + b.y - ts.y) / 2}, t, 17, kWhite);
  }
  if (!fullscreen_) d->AddRect(a, b, u32(theme_.line), px(12), std::max(1.0f, px(1)));
  const bool escape = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
  const bool twice = ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && ImGui::IsMouseHoveringRect(a, b, false);
  if (fullscreen_ && (escape || twice)) fullscreen_ = false, SDL_SetWindowFullscreen(window_, false);
  else if (twice) fullscreen_ = true, SDL_SetWindowFullscreen(window_, true);
  else if (escape || close) viewing_.clear();
}

void App::leaveView() {
  if (fullscreen_) SDL_SetWindowFullscreen(window_, false);
  fullscreen_ = false;
  viewing_.clear();
}

// ---- Form ---------------------------------------------------------------------------

std::string App::freeName(Kind k) const {
  for (int i = 1;; ++i) {
    const std::string n = std::string(kindName(k)) + (i > 1 ? " " + std::to_string(i) : "");
    if (std::none_of(cards_.begin(), cards_.end(), [&](auto& c) { return c->stream->config().name == n; })) return n;
  }
}

int App::freePort(Kind k) const {
  for (int p = isVideo(k) ? 5010 : 5020;; p += 2)
    if (std::none_of(cards_.begin(), cards_.end(), [&](auto& c) { return c->stream->config().port == p; })) return p;
}

void App::beginNew(Kind k) {
  StreamConfig c = defaults(k);
  c.name = freeName(k);
  c.port = freePort(k);
  if (isSend(k) && !store_.settings.recentHosts.empty()) c.host = store_.settings.recentHosts.front();
  beginEdit(std::move(c), true);
}

void App::beginEdit(StreamConfig c, bool isNew) {
  Editing e;
  e.isNew = isNew;
  e.size = 5;
  for (int i = 0; i < 5; ++i)
    if (kSizes[i].w == c.width && kSizes[i].h == c.height) e.size = i;
  if (!isVideo(c.kind)) e.devices = listAudioDevices(isSend(c.kind));
  e.c = std::move(c);
  edit_ = std::move(e);
  openEditor_ = true;
}

void App::finishEdit(bool start) {
  Editing& e = *edit_;
  auto trim = [](std::string& s) {
    while (!s.empty() && s.back() == ' ') s.pop_back();
    while (!s.empty() && s.front() == ' ') s.erase(s.begin());
  };
  trim(e.c.name);
  trim(e.c.host);
  trim(e.c.virtualName);
  if (e.c.name.empty()) e.c.name = freeName(e.c.kind);
  clamp(e.c);
  e.problem = problemWith(e.c);
  for (auto& c : cards_) {
    const StreamConfig& o = c->stream->config();
    if (o.id == e.c.id) continue;
    if (o.name == e.c.name) e.problem = "Another stream already has this name.";
    if (!isVideo(o.kind) && !isVideo(e.c.kind) && o.virtualDevice && e.c.virtualDevice && deviceName(o) == deviceName(e.c))
      e.problem = o.name + " already has a device called " + deviceName(o) + ".";
    if (!isSend(o.kind) && !isSend(e.c.kind) && o.port == e.c.port) e.problem = o.name + " already listens on port " + std::to_string(o.port) + ".";
  }
  if (!e.problem.empty()) return;
  if (isSend(e.c.kind)) {
    auto& r = store_.settings.recentHosts;
    r.erase(std::remove(r.begin(), r.end(), e.c.host), r.end());
    r.insert(r.begin(), e.c.host);
    if (r.size() > 8) r.resize(8);
  }
  Card* c = find(e.c.id);
  if (c) {
    c->stream->setConfig(e.c);
  } else {
    cards_.push_back(std::make_unique<Card>());
    c = cards_.back().get();
    c->stream = std::make_unique<Stream>(e.c);
  }
  if (start) c->stream->start();
  if (removed_) removed_.reset(), toast_.clear();  // its name or port may be in use again now
  save();
  edit_.reset();
  ImGui::CloseCurrentPopup();
}

namespace {
// The title of a dialog, on a band across its top like the one of the window.
void titleBand(const char* icon, const std::string& title) {
  ImDrawList* d = ImGui::GetWindowDrawList();
  const ImVec2 w = ImGui::GetWindowPos(), p = ImGui::GetCursorScreenPos();
  const float width = ImGui::GetWindowWidth(), h = px(52), one = std::max(1.0f, px(1));
  d->PushClipRect(w, {w.x + width, w.y + h}, false);
  d->AddRectFilled({w.x + one, w.y + one}, {w.x + width - one, w.y + h}, u32(look.theme.surface), px(13), ImDrawFlags_RoundTop);
  d->AddRectFilled({w.x, w.y + h - one}, {w.x + width, w.y + h}, u32(look.theme.line));
  drawIcon(d, {p.x + px(10), w.y + h / 2}, icon, 21, look.theme.mark);
  drawText(d, {p.x + px(32), w.y + (h - textSize("X", 18, true).y) / 2}, title, 18, look.theme.ink, true, ImGui::GetContentRegionAvail().x - px(34));
  d->PopClipRect();
  ImGui::SetCursorScreenPos({p.x, w.y + h + px(18)});
}
// A row of the form: the label left, the control right, all on the same two lines.
void row(const char* label, float labelW, const char* tip = nullptr) {
  const ImVec2 p = ImGui::GetCursorScreenPos();
  drawText(ImGui::GetWindowDrawList(), {p.x, p.y + (ImGui::GetFrameHeight() - textSize(label, 15).y) / 2}, label, 15, look.theme.ink);
  if (tip && ImGui::IsMouseHoveringRect(p, {p.x + labelW, p.y + ImGui::GetFrameHeight()})) ImGui::SetTooltip("%s", tip);
  ImGui::SetCursorScreenPos({p.x + labelW, p.y});
}
void switchRow(const char* label, float labelW, const char* id, bool* on, const char* says) {
  row(label, labelW);
  const ImVec2 p = ImGui::GetCursorScreenPos();
  const float h = ImGui::GetFrameHeight();
  ImGui::SetCursorScreenPos({p.x, p.y + (h - px(26)) / 2});
  toggle(id, on);
  drawText(ImGui::GetWindowDrawList(), {p.x + px(56), p.y + (h - textSize(says, 14).y) / 2}, says, 14, look.theme.ink2);
  ImGui::SetCursorScreenPos({p.x - labelW, p.y});
  ImGui::Dummy({labelW, h});
}
}  // namespace

void App::editor() {
  const ImGuiViewport* vp = ImGui::GetMainViewport();
  const float w = std::min(px(620), vp->Size.x - px(40));
  ImGui::SetNextWindowPos({vp->Pos.x + vp->Size.x / 2, vp->Pos.y + vp->Size.y / 2}, ImGuiCond_Always, {0.5f, 0.5f});
  ImGui::SetNextWindowSizeConstraints({w, 0}, {w, vp->Size.y - px(32)});
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(24), px(20)));
  if (ImGui::BeginPopupModal("editor", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize)) {
    if (!edit_) {
      ImGui::CloseCurrentPopup();
    } else {
      Editing& e = *edit_;
      const float full = ImGui::GetContentRegionAvail().x, label = px(160), field = full - label;
      ImDrawList* d = ImGui::GetWindowDrawList();
      titleBand(kindIcon(e.c.kind), e.isNew ? kindTitle(e.c.kind) : "Change " + e.c.name);

      // Only the rows scroll; the buttons below always stay in sight.
      ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
      ImGui::SetNextWindowSizeConstraints({full, 0}, {full, vp->Size.y - px(210)});
      ImGui::BeginChild("rows", {full, 0}, ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysAutoResize, ImGuiWindowFlags_NoBackground);
      ImGui::PopStyleVar();
      const float f = field - (ImGui::GetScrollMaxY() > 0 ? px(18) : 0);
      row("Name", label);
      textField("##name", &e.c.name, "For yourself and the mixer", f);
      if (isSend(e.c.kind)) {
        row("Send to", label);
        const auto& recent = store_.settings.recentHosts;
        const float b = ImGui::GetFrameHeight();
        if (e.focus && e.c.host.empty()) ImGui::SetKeyboardFocusHere();
        textField("##host", &e.c.host, "Address or name of the other computer", recent.empty() ? f : f - b - px(6));
        if (!recent.empty()) {
          ImGui::SameLine(0, px(6));
          if (iconButton("recent", icon::chevron_down, "Used before", b / look.scale)) ImGui::OpenPopup("recent hosts");
          if (ImGui::BeginPopup("recent hosts")) {
            for (auto& r : recent)
              if (menuItem(nullptr, r.c_str(), r == e.c.host)) e.c.host = r;
            ImGui::EndPopup();
          }
        }
      }
      e.focus = false;
      row("Port", label, "Both computers need the same number.");
      number("port", &e.c.port, 1024, 65535, nullptr, f);
      if (isVideo(e.c.kind)) editorPicture(label, f);
      else editorSound(label, f);
      ImGui::EndChild();

      if (!e.problem.empty()) {
        const ImVec2 q = ImGui::GetCursorScreenPos();
        d->AddRectFilled(q, {q.x + full, q.y + px(38)}, u32(theme_.pick), px(9));
        drawIcon(d, {q.x + px(20), q.y + px(19)}, icon::triangle_alert, 17, theme_.mark);
        drawText(d, {q.x + px(40), q.y + (px(38) - textSize("X", 14).y) / 2}, e.problem, 14, theme_.ink, false, full - px(50));
        ImGui::Dummy({full, px(38)});
      }
      ImGui::Dummy({1, px(2)});
      const float gap = px(10), bw = (full - 2 * gap) / 3;
      const bool escape = ImGui::IsKeyPressed(ImGuiKey_Escape, false) && ImGui::GetCurrentContext()->OpenPopupStack.Size == 1;
      if (button("cancel", nullptr, "Cancel", {bw, px(42)}) || escape) {
        edit_.reset();
        ImGui::CloseCurrentPopup();
      } else {
        const Card* old = find(e.c.id);
        const bool running = old && old->stream->running();
        ImGui::SameLine(0, gap);
        if (button("save", nullptr, running ? "Save, stay live" : "Save", {bw, px(42)})) {
          finishEdit(false);
        } else {
          ImGui::SameLine(0, gap);
          const bool enter = ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Enter);
          if (button("start", icon::play, running ? "Save and restart" : "Save and start", {bw, px(42)}, Style::Primary) || enter) finishEdit(true);
        }
      }
    }
    ImGui::EndPopup();
  }
  ImGui::PopStyleVar();
}

namespace {
void networkRows(StreamConfig& c, float label, float f) {
  if (!isSend(c.kind)) {
    row("Listen on", label, "Only when this computer has more than one network and you want to use just one.");
    textField("##listen", &c.host, "Every address of this computer", f);
  }
  row("Network buffer", label, "0 chooses by itself.");
  number("buf", &c.socketBuffer, 0, 64 << 20, c.socketBuffer ? "bytes" : "automatic", f, 65536);
}
}  // namespace

void App::editorPicture(float label, float f) {
  StreamConfig& c = edit_->c;
  if (c.kind == Kind::SendScreen) {
    row("Size", label);
    std::vector<const char*> names;
    for (auto& s : kSizes) names.push_back(s.label);
    if (segments("size", names, &edit_->size, f) && edit_->size < 5) c.width = kSizes[edit_->size].w, c.height = kSizes[edit_->size].h;
    if (edit_->size == 5) {
      if (c.width <= 0) c.width = 1600, c.height = 900;
      const float half = (f - px(10)) / 2;
      row("", label);
      number("w", &c.width, 160, 7680, "wide", half, 2);
      ImGui::SameLine(0, px(10));
      number("h", &c.height, 90, 4320, "high", half, 2);
    }
    row("Pictures per second", label);
    int fps = c.fps == 30 ? 0 : c.fps == 60 ? 1 : c.fps == 120 ? 2 : -1;
    if (segments("fps", {"30", "60", "120"}, &fps, f)) c.fps = fps == 0 ? 30 : fps == 1 ? 60 : 120;
    row("Data per second", label, "More is sharper, and needs a better network.");
    const std::string unit = "kbps  =  " + rateText(c.videoKbps);
    number("rate", &c.videoKbps, 500, 200000, c.videoKbps < 1000 ? "kbps" : unit.c_str(), f, 1000);
    if (screenChosenByNumber()) {
      row("Screen", label);
      int n = c.screenIndex + 1;
      if (number("screen", &n, 1, 16, nullptr, f)) c.screenIndex = n - 1;
    }
    switchRow("Mouse pointer", label, "cursor", &c.showCursor, c.showCursor ? "In the picture" : "Left out");
  } else {
    row("Wait for late data", label, "Higher survives a bad Wi-Fi, lower is more direct.");
    number("delay", &c.delayMs, 0, 5000, "ms", f, 10);
  }

  switchRow("Starts with the app", label, "auto", &c.autoStart, c.autoStart ? "Yes" : "No");
  if (!disclosure("Advanced", &edit_->advanced)) return;
  if (c.kind == Kind::SendScreen) {
    static const std::vector<std::pair<std::string, std::string>> encoders = [] {
      std::vector<std::pair<std::string, std::string>> v;
      for (auto& e : availableEncoders()) v.emplace_back(e.id, e.label);
      return v;
    }();
    auto same = [](std::initializer_list<const char*> l) {
      std::vector<std::pair<std::string, std::string>> v;
      for (auto* s : l) v.emplace_back(s, s);
      return v;
    };
    row("Encoder", label, "If it doesn't work on this computer, the next one is used.");
    combo("##enc", encoders, &c.encoder, f);
    row("Rate control", label);
    combo("##rc", {{"cbr", "Constant data"}, {"vbr", "Variable data"}, {"cqp", "Constant quality"}}, &c.rateControl, f);
    if (c.rateControl == "cqp") {
      row("Quality", label, "Lower is better. With 0 the processor loses nothing at all, and that needs a very fast network.");
      number("q", &c.quality, 0, 51, c.quality ? "lower is better" : "the best there is", f);
    }
    row("Profile", label);
    combo("##profile", {{"high", "High"}, {"main", "Main"}, {"baseline", "Baseline, for old devices"}}, &c.profile, f);
    if (c.encoder == "auto" || c.encoder == "x264") {
      row("Processor speed", label, "Only when the processor does the work. Slower looks better and costs more.");
      combo("##speed", same({"ultrafast", "superfast", "veryfast", "faster", "fast", "medium", "slow", "slower", "veryslow"}), &c.speedPreset, f);
      row("Processor tuning", label);
      combo("##tune", {{"zerolatency", "Least delay"}, {"none", "None"}, {"film", "Film"}, {"animation", "Animation"}, {"grain", "Grain"}, {"stillimage", "Still image"}, {"fastdecode", "Easy to play"}}, &c.tune, f);
    }
  }
  networkRows(c, label, f);
}

void App::editorSound(float label, float f) {
  StreamConfig& c = edit_->c;
  const bool send = isSend(c.kind);
  std::vector<std::pair<std::string, std::string>> devices{{"", send ? "Follow the system's default" : "The system's speakers"}};
  bool known = c.device.empty();
  for (auto& d : edit_->devices) devices.emplace_back(d.id, d.label), known |= d.id == c.device;
  if (!known) devices.emplace_back(c.device, c.device + " (not there now)");
  const bool free = send ? !c.virtualDevice : !c.virtualDevice || c.alsoSpeakers;
  if (free) {
    row(send ? "Record from" : "Play on", label);
    combo("##device", devices, &c.device, f);
  }
  if (virtualDevicesSupported()) {
    switchRow(send ? "Virtual speaker" : "Virtual microphone", label, "virtual", &c.virtualDevice,
              send ? "Programs can play to it, and that is sent" : "Programs like Discord can record it");
    if (c.virtualDevice) {
      row("Its name", label);
      textField("##vname", &c.virtualName, (c.virtualName.empty() ? deviceName(c) : std::string()).c_str(), f);
      if (!send) switchRow("Hear it too", label, "also", &c.alsoSpeakers, c.alsoSpeakers ? "Also plays on the speakers" : "Only the microphone");
    }
  }
  row("Sound", label);
  int codec = c.codec == "aac";
  if (segments("codec", {"Opus, least delay", "AAC"}, &codec, f)) c.codec = codec ? "aac" : "opus";
  if (send) {
    row("Data per second", label);
    number("kbps", &c.audioKbps, 16, 512, "kbps", f, 16);
  } else {
    row("Wait for late data", label, "Higher survives a bad Wi-Fi, lower is more direct.");
    number("delay", &c.delayMs, 0, 5000, "ms", f, 10);
  }
  switchRow("Starts with the app", label, "auto", &c.autoStart, c.autoStart ? "Yes" : "No");
  if (!disclosure("Advanced", &edit_->advanced)) return;
  row("Channels", label, "Both computers need the same.");
  std::string count = std::to_string(c.channels);
  if (combo("##ch", {{"1", "1, mono"}, {"2", "2, stereo"}, {"3", "3, with a centre"}, {"4", "4, with two at the back"}, {"5", "5, surround without bass"}, {"6", "6, surround 5.1"}, {"7", "7, surround 6.1"}, {"8", "8, surround 7.1"}}, &count, f))
    c.channels = std::stoi(count);
  if (c.codec == "aac") {
    row("Sample rate", label, "Both computers need the same.");
    int r = c.sampleRate == 44100 ? 0 : c.sampleRate == 96000 ? 2 : 1;
    if (segments("sr", {"44.1 kHz", "48 kHz", "96 kHz"}, &r, f)) c.sampleRate = r == 0 ? 44100 : r == 2 ? 96000 : 48000;
  } else if (send) {
    row("Made for", label);
    int m = c.opusMode == "voip" ? 1 : c.opusMode == "lowdelay" ? 2 : 0;
    if (segments("mode", {"Everything", "Speech", "Least delay"}, &m, f)) c.opusMode = m == 1 ? "voip" : m == 2 ? "lowdelay" : "audio";
  }
  row("Buffer time", label, "How much sound is kept ready. Raise it if the sound crackles. 0 chooses by itself.");
  number("out", &c.outputDelayMs, 0, 10000, c.outputDelayMs ? "ms" : "automatic", f, 10);
  row("Latency time", label, "How much sound is passed on at once. Lower is more direct, and more work. 0 chooses by itself.");
  number("latency", &c.latencyMs, 0, 10000, c.latencyMs ? "ms" : "automatic", f, 5);
  networkRows(c, label, f);
}

// ---- Small things -------------------------------------------------------------------

void App::connectHelp() {
  const ImGuiViewport* vp = ImGui::GetMainViewport();
  const float w = std::min(px(600), vp->Size.x - px(40));
  ImGui::SetNextWindowPos({vp->Pos.x + vp->Size.x / 2, vp->Pos.y + vp->Size.y / 2}, ImGuiCond_Always, {0.5f, 0.5f});
  ImGui::SetNextWindowSize({w, 0});
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(24), px(20)));
  if (ImGui::BeginPopupModal("help", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize)) {
    Card* c = find(helping_);
    if (!c) {
      ImGui::CloseCurrentPopup();
    } else {
      const StreamConfig& cfg = c->stream->config();
      const bool video = isVideo(cfg.kind);
      titleBand(icon::info, "Receive " + cfg.name);
      ImGui::PushTextWrapPos(0);
      text("With KK Caster", 15, true);
      text((std::string("On the other computer choose \"") + (video ? "Receive a screen" : "Receive sound") + "\" and fill in port " + std::to_string(cfg.port) + ".").c_str());
      ImGui::Dummy({1, px(4)});
      text("With VLC, mpv or ffplay", 15, true);
      if (cfg.kind == Kind::SendSound && cfg.codec == "opus" && cfg.channels > 2) text("These can't play Opus with more than two channels. Choose AAC for this stream, or use KK Caster or GStreamer there.");
      else text("Save the file below on the other computer and open it there.");
      ImGui::PopTextWrapPos();
      ImGui::Dummy({1, px(6)});
      const float full = ImGui::GetContentRegionAvail().x, bw = (full - 2 * px(10)) / 3;
      if (button("save", icon::folder_open, "Save file", {bw, px(42)}, Style::Primary)) {
        gchar* safe = g_strdelimit(g_strdup((cfg.name + ".sdp").c_str()), "/\\:*?\"<>|", '-');
        SDL_ShowSaveFileDialog(
            [](void* p, const char* const* files, int) {
              std::unique_ptr<std::string> sdp(static_cast<std::string*>(p));
              if (files && *files) g_file_set_contents(*files, sdp->c_str(), -1, nullptr);
            },
            new std::string(sdpFor(cfg)), window_, nullptr, 0, safe);
        g_free(safe);
      }
      ImGui::SameLine(0, px(10));
      if (button("copy", icon::copy, "Copy text", {bw, px(42)})) SDL_SetClipboardText(sdpFor(cfg).c_str()), say("Copied.");
      ImGui::SameLine(0, px(10));
      if (button("close", nullptr, "Close", {bw, px(42)}) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
  }
  ImGui::PopStyleVar();
}

void App::chooseTheme(const std::string& name) {
  Settings& s = store_.settings;
  if (name == "own" && !s.hasOwn) s.own = colorsOf(theme_), s.hasOwn = true;  // begin with what is on screen now
  s.theme = name;
  themed_ = false;
  save();
}

void App::colors() {
  const ImGuiViewport* vp = ImGui::GetMainViewport();
  // To the right, so the change is visible in the rest of the window
  ImGui::SetNextWindowPos({vp->Pos.x + vp->Size.x - px(20), vp->Pos.y + px(80)}, ImGuiCond_Always, {1, 0});
  ImGui::SetNextWindowSize({px(400), 0});
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(20), px(18)));
  ImGui::PushStyleColor(ImGuiCol_ModalWindowDimBg, ImVec4(0, 0, 0, 0));
  if (ImGui::BeginPopupModal("colors", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize)) {
    titleBand(icon::palette, "My own colours");
    OwnColors& o = store_.settings.own;
    const float full = ImGui::GetContentRegionAvail().x, label = px(180);
    const std::pair<const char*, unsigned*> rows[] = {{"Background", &o.background}, {"Cards", &o.cards}, {"Text", &o.text}, {"Lines", &o.lines},
                                                      {"Buttons and icons", &o.accent}, {"Running streams", &o.live}, {"Glow", &o.glow}};
    for (auto& [name, v] : rows) {
      row(name, label);
      float c[3] = {(*v >> 16 & 255) / 255.f, (*v >> 8 & 255) / 255.f, (*v & 255) / 255.f};
      ImGui::PushID(name);
      ImGui::SetNextItemWidth(full - label);
      if (ImGui::ColorEdit3("##c", c, ImGuiColorEditFlags_DisplayHex | ImGuiColorEditFlags_NoLabel | ImGuiColorEditFlags_NoOptions)) {
        auto part = [](float f) { return static_cast<unsigned>(std::clamp(f, 0.0f, 1.0f) * 255 + 0.5f); };
        *v = part(c[0]) << 16 | part(c[1]) << 8 | part(c[2]);
        themed_ = false;
      }
      ImGui::PopID();
    }
    ImGui::Dummy({1, px(2)});
    const float bw = (full - px(10)) / 2;
    if (button("reset", icon::undo, "Start over", {bw, px(42)})) o = OwnColors{}, themed_ = false;
    ImGui::SetItemTooltip("Back to the colours of Kompas dark");
    ImGui::SameLine(0, px(10));
    if (button("done", icon::check, "Done", {bw, px(42)}, Style::Primary) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) save(), ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
  }
  ImGui::PopStyleColor();
  ImGui::PopStyleVar();
}

void App::toast() {
  if (toast_.empty()) return;
  const ImGuiViewport* vp = ImGui::GetMainViewport();
  const bool undo = removed_.has_value();
  const ImVec2 ts = textSize(toast_.c_str(), 15);
  const float h = px(48), w = ts.x + px(36) + (undo ? px(96) : offerStart_ ? px(136) : 0);
  ImGui::SetNextWindowPos({vp->Pos.x + vp->Size.x / 2, vp->Pos.y + vp->Size.y - px(20)}, ImGuiCond_Always, {0.5f, 1});
  ImGui::SetNextWindowSize({w, h});
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
  ImGui::PushStyleColor(ImGuiCol_WindowBg, theme_.bg2);
  ImGui::PushStyleColor(ImGuiCol_Border, theme_.mark);
  ImGui::Begin("toast", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav);
  const ImVec2 p = ImGui::GetWindowPos();
  drawText(ImGui::GetWindowDrawList(), {p.x + px(18), p.y + (h - ts.y) / 2}, toast_, 15, theme_.ink);
  if (undo) {
    ImGui::SetCursorScreenPos({p.x + w - px(88), p.y + px(7)});
    if (button("undo", nullptr, "Undo", {px(80), px(34)}, Style::Primary)) {
      auto card = std::make_unique<Card>();
      card->stream = std::make_unique<Stream>(*removed_);
      if (removedWasRunning_) card->stream->start();
      cards_.insert(cards_.begin() + static_cast<ptrdiff_t>(std::min(removedFrom_, cards_.size())), std::move(card));
      removed_.reset();
      toast_.clear();
      save();
    }
  } else if (offerStart_) {
    ImGui::SetCursorScreenPos({p.x + w - px(128), p.y + px(7)});
    if (button("start-all", icon::play, "Start them", {px(120), px(34)}, Style::Primary)) {
      offerStart_ = false;
      toast_.clear();
      startAutomatic();
    }
  }
  ImGui::End();
  ImGui::PopStyleColor(2);
  ImGui::PopStyleVar();
}

}  // namespace kk::ui

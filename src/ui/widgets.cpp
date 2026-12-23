#include "ui/widgets.h"

#include <algorithm>
#include <cmath>

#include "font_icons.h"
#include "font_mono.h"
#include "font_regular.h"
#include "font_semibold.h"
#include "imgui_internal.h"
#include "misc/cpp/imgui_stdlib.h"
#include "ui/icons.h"

namespace kk::ui {

Look look;

void loadFonts() {
  ImGuiIO& io = ImGui::GetIO();
  auto font = [&](const unsigned char* data, size_t n, const char* name) {
    ImFontConfig f;
    f.FontDataOwnedByAtlas = false;
    f.OversampleH = 2;
    std::snprintf(f.Name, sizeof f.Name, "%s", name);
    return io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(data), static_cast<int>(n), 15, &f);
  };
  look.regular = font(font_regular, sizeof font_regular, "Inter");
  look.semibold = font(font_semibold, sizeof font_semibold, "Inter SemiBold");
  look.mono = font(font_mono, sizeof font_mono, "JetBrains Mono");
  look.icons = font(font_icons, sizeof font_icons, "Lucide");
}

const char* stateName(State s) {
  switch (s) {
    case State::Stopped: return "Stopped";
    case State::Asking: return "Choose a screen";
    case State::Starting: return "Starting";
    case State::Live: return "Live";
    case State::Waiting: return "Waiting for data";
    case State::Retrying: return "Trying again";
    default: return "Can't start";
  }
}

std::string rateText(double kbps) {
  char b[32];
  if (kbps >= 1000) std::snprintf(b, sizeof b, "%.1f Mbps", kbps / 1000);
  else std::snprintf(b, sizeof b, "%.0f kbps", kbps);
  return b;
}

namespace {
ImVec2 add(ImVec2 a, float x, float y) { return {a.x + x, a.y + y}; }
ImFont* pick(bool bold, ImFont* font) { return font ? font : bold ? look.semibold : look.regular; }

void focusRing(ImDrawList* d, ImVec2 a, ImVec2 b, float rounding) {
  if (ImGui::IsItemFocused() && ImGui::GetIO().NavVisible)
    d->AddRect(add(a, -px(2), -px(2)), add(b, px(2), px(2)), u32(look.theme.mark), rounding + px(2), px(2));
}
void pointer() {
  if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
}
}  // namespace

ImVec2 textSize(const char* s, float size, bool bold, ImFont* font) {
  return pick(bold, font)->CalcTextSizeA(size * look.scale, FLT_MAX, 0, s);
}

void text(const char* s, float size, bool bold, bool second) {
  ImGui::PushFont(pick(bold, nullptr), size);
  ImGui::PushStyleColor(ImGuiCol_Text, second ? look.theme.ink2 : look.theme.ink);
  ImGui::TextUnformatted(s);
  ImGui::PopStyleColor();
  ImGui::PopFont();
}

void drawText(ImDrawList* d, ImVec2 pos, const std::string& s, float size, const ImVec4& color, bool bold, float maxWidth, ImFont* font) {
  ImFont* f = pick(bold, font);
  const float fs = size * look.scale;
  pos = {IM_ROUND(pos.x), IM_ROUND(pos.y)};
  if (maxWidth > 0 && f->CalcTextSizeA(fs, FLT_MAX, 0, s.c_str()).x > maxWidth) {
    const char* rest = nullptr;
    const float dots = f->CalcTextSizeA(fs, FLT_MAX, 0, "\xe2\x80\xa6").x;
    f->CalcTextSizeA(fs, std::max(maxWidth - dots, 1.0f), 0, s.c_str(), nullptr, &rest);
    d->AddText(f, fs, pos, u32(color), (std::string(s.c_str(), rest) + "\xe2\x80\xa6").c_str());
    return;
  }
  d->AddText(f, fs, pos, u32(color), s.c_str());
}

void drawIcon(ImDrawList* d, ImVec2 c, const char* icon, float size, const ImVec4& color) {
  const float fs = IM_ROUND(size * look.scale);
  const ImVec2 s = look.icons->CalcTextSizeA(fs, FLT_MAX, 0, icon);
  d->AddText(look.icons, fs, {IM_ROUND(c.x - s.x / 2), IM_ROUND(c.y - s.y / 2)}, u32(color), icon);
}

void drawGlow(ImDrawList* d, ImVec2 c, float r, const ImVec4& color) {
  if (look.glow) d->AddImage(look.glow, add(c, -r, -r), add(c, r, r), {0, 0}, {1, 1}, u32(color));
}

void glowBox(ImDrawList* d, ImVec2 a, ImVec2 b, float rounding, const ImVec4& color, float strength) {
  // Rings of one pixel that get fainter outwards: a soft light around the edge, without textures.
  const int n = static_cast<int>(px(11));
  for (int i = 0; i < n; ++i) {
    const float o = 0.5f + static_cast<float>(i), k = 1 - o / static_cast<float>(n);
    d->AddRect(add(a, -o, -o), add(b, o, o), u32(fade(color, strength * 0.75f * k * k)), rounding + o, 1.0f);
  }
}

float ease(ImGuiID id, bool on, float seconds) {
  float* v = ImGui::GetStateStorage()->GetFloatRef(id ^ 0x5bd1e995, on ? 1.0f : 0.0f);
  const float target = on ? 1.0f : 0.0f;
  if (!look.motion) return *v = target;
  if (*v != target) {
    const float step = std::min(ImGui::GetIO().DeltaTime, 0.05f) / seconds;
    *v = on ? std::min(*v + step, 1.0f) : std::max(*v - step, 0.0f);
    look.settling = true;
  }
  return *v * *v * (3 - 2 * *v);
}

bool button(const char* id, const char* icon, const char* label, ImVec2 size, Style style, bool enabled) {
  const Theme& t = look.theme;
  const ImVec2 ts = textSize(label, 15, true);
  const float iconW = icon ? px(18) : 0, gap = icon && *label ? px(9) : 0;
  size = {size.x > 0 ? size.x : ts.x + iconW + gap + px(32), size.y > 0 ? size.y : px(40)};
  ImGui::BeginDisabled(!enabled);
  const bool pressed = ImGui::InvisibleButton(id, size);
  ImGui::EndDisabled();
  if (enabled) pointer();
  const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
  ImDrawList* d = ImGui::GetWindowDrawList();
  const float h = ease(ImGui::GetItemID(), enabled && ImGui::IsItemHovered()), r = px(10);
  const float dim = enabled ? 1.0f : 0.5f;
  ImVec4 ink = t.ink, mark = t.mark;
  if (style == Style::Primary) {
    if (enabled) glowBox(d, a, b, r, t.accent, 0.30f + 0.35f * h);
    d->AddRectFilled(a, b, u32(fade(mix(kWhite, t.accent, 0.14f * h), dim)), r);
    ink = mark = t.onAccent;
  } else if (style == Style::Plain) {
    if (h > 0) glowBox(d, a, b, r, t.glow, 0.45f * h);
    d->AddRectFilled(a, b, u32(mix(t.ink, t.surface, 0.05f * h)), r);
    d->AddRect(a, b, u32(mix(t.mark, t.line, h)), r, std::max(1.0f, px(1)));
  } else if (h > 0) {
    d->AddRectFilled(a, b, u32(fade(t.ink, 0.10f * h)), r);
  }
  const float w = ts.x + iconW + gap;
  float x = (a.x + b.x - w) / 2;
  const float cy = (a.y + b.y) / 2;
  if (icon) drawIcon(d, {x + iconW / 2, cy}, icon, 18, fade(mark, dim)), x += iconW + gap;
  drawText(d, {x, cy - ts.y / 2}, label, 15, fade(ink, dim), true);
  focusRing(d, a, b, r);
  return pressed && enabled;
}

bool iconButton(const char* id, const char* icon, const char* tip, float size, bool chosen) {
  const Theme& t = look.theme;
  const bool pressed = ImGui::InvisibleButton(id, {px(size), px(size)});
  pointer();
  const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
  ImDrawList* d = ImGui::GetWindowDrawList();
  const float h = ease(ImGui::GetItemID(), ImGui::IsItemHovered());
  d->AddRectFilled(a, b, u32(mix(t.ink, t.surface, 0.07f * h)), px(9));
  if (chosen) d->AddRectFilled(a, b, u32(t.pick), px(9));
  d->AddRect(a, b, u32(mix(t.mark, t.line, chosen ? 1 : h)), px(9), std::max(1.0f, px(chosen ? 1.5f : 1)));
  drawIcon(d, {(a.x + b.x) / 2, (a.y + b.y) / 2}, icon, size * 0.48f, t.mark);
  focusRing(d, a, b, px(9));
  if (tip && *tip) ImGui::SetItemTooltip("%s", tip);
  return pressed;
}

bool toggle(const char* id, bool* on) {
  const Theme& t = look.theme;
  const ImVec2 size{px(44), px(26)};
  const bool pressed = ImGui::InvisibleButton(id, size);
  if (pressed) *on = !*on;
  pointer();
  const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
  ImDrawList* d = ImGui::GetWindowDrawList();
  const float k = ease(ImGui::GetItemID(), *on);
  if (k > 0) glowBox(d, a, b, size.y / 2, t.accent, 0.35f * k);
  d->AddRectFilled(a, b, u32(mix(t.accent, fade(t.ink, 0.25f), k)), size.y / 2);
  const float r = size.y / 2 - px(4);
  d->AddCircleFilled({a.x + size.y / 2 + (size.x - size.y) * k, (a.y + b.y) / 2}, r, u32(mix(t.onAccent, kWhite, k)));
  focusRing(d, a, b, size.y / 2);
  return pressed;
}

bool segments(const char* id, const std::vector<const char*>& labels, int* chosen, float width) {
  const Theme& t = look.theme;
  ImGui::PushID(id);
  ImDrawList* d = ImGui::GetWindowDrawList();
  const ImVec2 p = ImGui::GetCursorScreenPos();
  const float h = ImGui::GetFrameHeight(), gap = px(6), n = static_cast<float>(labels.size());
  bool changed = false;
  for (int i = 0; i < static_cast<int>(labels.size()); ++i) {
    const float x0 = IM_ROUND(p.x + (width + gap) * i / n), x1 = IM_ROUND(p.x + (width + gap) * (i + 1) / n - gap);
    ImGui::SetCursorScreenPos({x0, p.y});
    ImGui::PushID(i);
    if (ImGui::InvisibleButton("part", {x1 - x0, h}) && *chosen != i) *chosen = i, changed = true;
    pointer();
    const ImVec2 a{x0, p.y}, b{x1, p.y + h};
    const bool on = *chosen == i;
    const float k = ease(ImGui::GetItemID(), ImGui::IsItemHovered());
    d->AddRectFilled(a, b, u32(mix(t.ink, t.surface, 0.06f * k)), px(9));
    if (on) d->AddRectFilled(a, b, u32(t.pick), px(9));
    d->AddRect(a, b, u32(on ? t.accent : mix(t.mark, t.line, k)), px(9), std::max(1.0f, px(on ? 1.5f : 1)));
    const ImVec2 ts = textSize(labels[i], 14, on);
    drawText(d, {(a.x + b.x - ts.x) / 2, (a.y + b.y - ts.y) / 2}, labels[i], 14, t.ink, on);
    focusRing(d, a, b, px(9));
    ImGui::PopID();
  }
  ImGui::PopID();
  return changed;
}

bool disclosure(const char* label, bool* open) {
  const float h = ImGui::GetFrameHeight();
  if (ImGui::InvisibleButton(label, {textSize(label, 15, true).x + px(34), h})) *open = !*open;
  pointer();
  const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
  ImDrawList* d = ImGui::GetWindowDrawList();
  const float k = ease(ImGui::GetItemID(), ImGui::IsItemHovered());
  if (k > 0) d->AddRectFilled({a.x - px(6), a.y}, b, u32(fade(look.theme.ink, 0.10f * k)), px(9));
  drawIcon(d, {a.x + px(8), (a.y + b.y) / 2}, *open ? icon::chevron_down : icon::chevron_right, 17, look.theme.mark);
  drawText(d, {a.x + px(22), (a.y + b.y - textSize(label, 15, true).y) / 2}, label, 15, look.theme.ink, true);
  focusRing(d, a, b, px(9));
  return *open;
}

bool combo(const char* id, const std::vector<std::pair<std::string, std::string>>& options, std::string* value, float width) {
  std::string shown = *value;
  for (auto& o : options)
    if (o.first == *value) shown = o.second;
  bool changed = false;
  ImGui::SetNextItemWidth(width);
  const ImVec2 p = ImGui::GetCursorScreenPos();
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(6), px(6)));
  if (ImGui::BeginCombo(id, shown.c_str(), ImGuiComboFlags_NoArrowButton | ImGuiComboFlags_HeightLarge)) {
    for (auto& o : options) {
      ImGui::PushID(o.first.c_str());
      if (ImGui::Selectable(o.second.c_str(), o.first == *value, 0, {0, px(30)}) && o.first != *value) *value = o.first, changed = true;
      ImGui::PopID();
    }
    ImGui::EndCombo();
  }
  ImGui::PopStyleVar();
  [[maybe_unused]] ImGuiContext& g = *ImGui::GetCurrentContext();
  IMGUI_TEST_ENGINE_ITEM_INFO(ImGui::GetID(id), id, 0);  // ImGui forgets this one; only for the tests
  pointer();
  drawIcon(ImGui::GetWindowDrawList(), {p.x + width - px(18), p.y + ImGui::GetFrameHeight() / 2}, icon::chevron_down, 16, look.theme.mark);
  return changed;
}

bool number(const char* id, int* value, int min, int max, const char* unit, float width, int step) {
  // The field, its unit, and two buttons: together exactly `width`.
  ImGui::PushID(id);
  const float b = ImGui::GetFrameHeight(), gap = px(6);
  ImGui::SetNextItemWidth(width - 2 * (b + gap));
  bool changed = ImGui::InputInt("##n", value, 0, 0);
  const ImVec2 r0 = ImGui::GetItemRectMin(), r1 = ImGui::GetItemRectMax();
  if (unit && *unit) {
    const ImVec2 ts = textSize(unit, 14);
    drawText(ImGui::GetWindowDrawList(), {r1.x - ts.x - px(12), (r0.y + r1.y - ts.y) / 2}, unit, 14, look.theme.ink2);
  }
  if (ImGui::IsItemDeactivatedAfterEdit()) *value = std::clamp(*value, min, max), changed = true;
  for (int dir : {-1, 1}) {
    ImGui::SameLine(0, gap);
    ImGui::PushID(dir);
    ImGui::PushItemFlag(ImGuiItemFlags_ButtonRepeat, true);
    if (ImGui::InvisibleButton("step", {b, b})) *value = std::clamp(*value + dir * step, min, max), changed = true;
    ImGui::PopItemFlag();
    pointer();
    const ImVec2 a = ImGui::GetItemRectMin(), z = ImGui::GetItemRectMax(), c{(a.x + z.x) / 2, (a.y + z.y) / 2};
    ImDrawList* d = ImGui::GetWindowDrawList();
    const float h = ease(ImGui::GetItemID(), ImGui::IsItemHovered());
    d->AddRectFilled(a, z, u32(mix(look.theme.ink, look.theme.surface, 0.10f * h)), px(9));
    d->AddRect(a, z, u32(look.theme.line), px(9), std::max(1.0f, px(1)));
    const float l = px(5), w = std::max(1.0f, px(2));
    d->AddRectFilled({IM_ROUND(c.x - l), IM_ROUND(c.y - w / 2)}, {IM_ROUND(c.x + l), IM_ROUND(c.y - w / 2) + w}, u32(look.theme.mark));
    if (dir > 0) d->AddRectFilled({IM_ROUND(c.x - w / 2), IM_ROUND(c.y - l)}, {IM_ROUND(c.x - w / 2) + w, IM_ROUND(c.y + l)}, u32(look.theme.mark));
    focusRing(d, a, z, px(9));
    ImGui::PopID();
  }
  ImGui::PopID();
  return changed;
}

bool textField(const char* id, std::string* value, const char* hint, float width) {
  ImGui::SetNextItemWidth(width);
  return ImGui::InputTextWithHint(id, hint, value);
}

bool menuItem(const char* icon, const char* label, bool checked, bool enabled) {
  const Theme& t = look.theme;
  const float h = px(38), w = std::max(ImGui::GetContentRegionAvail().x, textSize(label, 15).x + px(84));
  ImGui::BeginDisabled(!enabled);
  const bool pressed = ImGui::InvisibleButton(label, {w, h});
  ImGui::EndDisabled();
  if (enabled) pointer();
  const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
  ImDrawList* d = ImGui::GetWindowDrawList();
  if (enabled && (ImGui::IsItemHovered() || (ImGui::IsItemFocused() && ImGui::GetIO().NavVisible))) d->AddRectFilled(a, b, u32(fade(t.ink, 0.10f)), px(8));
  const float dim = enabled ? 1.0f : 0.5f, cy = (a.y + b.y) / 2;
  if (icon) drawIcon(d, {a.x + px(20), cy}, icon, 17, fade(t.mark, dim));
  drawText(d, {a.x + px(40), cy - textSize(label, 15).y / 2}, label, 15, fade(t.ink, dim));
  if (checked) drawIcon(d, {b.x - px(18), cy}, icon::check, 17, t.mark);
  if (pressed) ImGui::CloseCurrentPopup();
  return pressed;
}

}  // namespace kk::ui

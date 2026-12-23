#include "ui/theme.h"

#include <algorithm>

namespace kk::ui {

ImVec4 mix(const ImVec4& a, const ImVec4& b, float p) {
  return {a.x * p + b.x * (1 - p), a.y * p + b.y * (1 - p), a.z * p + b.z * (1 - p), a.w * p + b.w * (1 - p)};
}
ImVec4 fade(ImVec4 c, float alpha) {
  c.w *= alpha;
  return c;
}

namespace {
ImVec4 hex(unsigned v) { return {(v >> 16 & 255) / 255.f, (v >> 8 & 255) / 255.f, (v & 255) / 255.f, 1}; }
unsigned hexOf(const ImVec4& c) {
  auto part = [](float f) { return static_cast<unsigned>(std::clamp(f, 0.0f, 1.0f) * 255 + 0.5f); };
  return part(c.x) << 16 | part(c.y) << 8 | part(c.z);
}
float brightness(const ImVec4& c) { return 0.299f * c.x + 0.587f * c.y + 0.114f * c.z; }
}  // namespace

Theme makeTheme(const std::string& name, bool systemIsDark, const OwnColors& own) {
  const std::string n = name == "system" ? (systemIsDark ? "kompas-dark" : "kompas-light") : name;
  const bool kompas = n.rfind("kompas", 0) == 0;
  Theme t;
  t.glow = kViolet;
  t.accent = t.mark = t.live = kOrange;
  t.onAccent = kBlack;
  if (n == "own") {
    t.bg = hex(own.background);
    t.bg2 = hex(own.cards);
    t.ink = hex(own.text);
    t.accent = t.mark = hex(own.accent);
    t.live = hex(own.live);
    t.glow = hex(own.glow);
    t.dark = brightness(t.bg) < 0.5f;
    t.surface = mix(t.ink, t.bg2, 0.07f);
    t.ink2 = mix(t.ink, t.bg2, 0.80f);
    t.line = hex(own.lines);
    t.onAccent = brightness(t.accent) < 0.5f ? kWhite : kBlack;
    t.pick = fade(t.accent, 0.20f);
    t.shine = 0.7f;
    return t;
  }
  t.dark = n == "kompas-dark" || n == "dark";
  if (t.dark) {
    t.bg = kompas ? hex(0x0c0917) : kBlack;
    t.bg2 = kompas ? hex(0x1c1329) : mix(kWhite, kBlack, 0.05f);
    t.surface = kompas ? hex(0x2c1f3f) : mix(kWhite, kBlack, 0.10f);
    t.ink = kWhite;
    t.ink2 = mix(kWhite, t.bg, 0.80f);
    t.line = kompas ? kPurple : mix(kWhite, kBlack, 0.24f);
    t.pick = fade(kOrange, 0.22f);
    t.glow = kompas ? kViolet : kOrange;
    t.shine = kompas ? 1.0f : 0.0f;
  } else {
    t.bg = mix(kBlack, kWhite, 0.05f);  // the company purple is never mixed with white
    t.bg2 = kWhite;
    t.surface = mix(kBlack, kWhite, 0.03f);
    t.ink = kBlack;
    t.ink2 = mix(kBlack, kWhite, 0.76f);
    t.line = mix(kBlack, kWhite, 0.20f);
    t.mark = t.live = kPurple;
    t.pick = fade(kOrange, 0.26f);
    t.glow = kOrange;
    t.shine = kompas ? 0.9f : 0.0f;
  }
  return t;
}

OwnColors colorsOf(const Theme& t) {
  return {hexOf(t.bg), hexOf(t.bg2), hexOf(t.ink), hexOf(t.line), hexOf(t.accent), hexOf(t.live), hexOf(t.glow)};
}

void applyTheme(const Theme& t, float scale) {
  ImGuiStyle s;
  s.WindowPadding = {16, 16};
  s.FramePadding = {12, 9};
  s.ItemSpacing = {10, 10};
  s.ItemInnerSpacing = {8, 6};
  s.WindowRounding = s.ChildRounding = 14;
  s.PopupRounding = 14;
  s.FrameRounding = 9;
  s.GrabRounding = 7;
  s.ScrollbarRounding = 9;
  s.ScrollbarSize = 12;
  s.WindowBorderSize = s.ChildBorderSize = s.PopupBorderSize = s.FrameBorderSize = 1;
  s.ScaleAllSizes(scale);
  s.FontSizeBase = 15;
  s.FontScaleDpi = scale;
  s.HoverDelayNormal = 0.5f;

  const ImVec4 none{0, 0, 0, 0}, hover = fade(t.ink, 0.09f);
  const ImVec4 field = t.bg;
  for (auto& c : s.Colors) c = none;
  auto set = [&](ImGuiCol i, const ImVec4& c) { s.Colors[i] = c; };
  set(ImGuiCol_Text, t.ink);
  set(ImGuiCol_TextDisabled, t.ink2);
  set(ImGuiCol_WindowBg, t.bg);
  set(ImGuiCol_PopupBg, t.bg2);
  set(ImGuiCol_Border, t.line);
  set(ImGuiCol_FrameBg, field);
  set(ImGuiCol_FrameBgHovered, mix(t.ink, field, 0.06f));
  set(ImGuiCol_FrameBgActive, mix(t.ink, field, 0.06f));
  set(ImGuiCol_ScrollbarGrab, fade(t.ink, 0.25f));
  set(ImGuiCol_ScrollbarGrabHovered, fade(t.ink, 0.40f));
  set(ImGuiCol_ScrollbarGrabActive, fade(t.ink, 0.50f));
  set(ImGuiCol_CheckMark, t.mark);
  set(ImGuiCol_SliderGrab, t.mark);
  set(ImGuiCol_SliderGrabActive, t.mark);
  set(ImGuiCol_ButtonHovered, hover);
  set(ImGuiCol_ButtonActive, fade(t.ink, 0.16f));
  set(ImGuiCol_Header, t.pick);
  set(ImGuiCol_HeaderHovered, hover);
  set(ImGuiCol_HeaderActive, t.pick);
  set(ImGuiCol_Separator, t.line);
  set(ImGuiCol_InputTextCursor, t.ink);
  set(ImGuiCol_TextSelectedBg, fade(kOrange, 0.35f));
  set(ImGuiCol_NavCursor, t.mark);
  set(ImGuiCol_ModalWindowDimBg, fade(t.dark ? ImVec4{0, 0, 0, 1} : kBlack, 0.55f));
  ImGui::GetStyle() = s;
}

}  // namespace kk::ui

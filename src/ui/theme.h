// The Kreative Kompas colours. Source: the company theme (kk-theme.css). Every colour here is one of the
// company's own or a mix of them; don't add others. Users can choose their own set next to these.
#pragma once
#include <string>

#include "core/config.h"
#include "imgui.h"

namespace kk::ui {

struct Theme {
  ImVec4 bg, bg2, surface;     // window and fields, cards, buttons and title bands
  ImVec4 ink, ink2;            // text, and nothing else is text
  ImVec4 line;                 // borders
  ImVec4 accent, onAccent;     // the main button and switches that are on, and the text on them
  ImVec4 mark, live, pick;     // icons, running things, behind the chosen one
  ImVec4 glow;                 // light only: hover and behind running things
  float shine = 1;             // how strong the light behind the page is
  bool dark = true;
};

inline const ImVec4 kPurple{0x5c / 255.f, 0x39 / 255.f, 0x8e / 255.f, 1};
inline const ImVec4 kOrange{0xf3 / 255.f, 0x94 / 255.f, 0x1f / 255.f, 1};
inline const ImVec4 kBlack{0x1d / 255.f, 0x1d / 255.f, 0x1b / 255.f, 1};
inline const ImVec4 kWhite{1, 1, 1, 1};
inline const ImVec4 kViolet{0xbf / 255.f, 0x4e / 255.f, 1, 1};           // light and hover only
inline const ImVec4 kPink{0xf1 / 255.f, 0x5b / 255.f, 0xb5 / 255.f, 1};  // light and hover only

ImVec4 mix(const ImVec4& a, const ImVec4& b, float partOfA);
ImVec4 fade(ImVec4 c, float alpha);
inline ImU32 u32(const ImVec4& c) { return ImGui::GetColorU32(c); }

// `name`: system, kompas-dark, dark, kompas-light, light, own. `own` is only used by the last one.
Theme makeTheme(const std::string& name, bool systemIsDark, const OwnColors& own);
// The colours of a theme as a start for the user's own set.
OwnColors colorsOf(const Theme& t);
void applyTheme(const Theme& t, float scale);

}  // namespace kk::ui

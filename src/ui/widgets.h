// The controls of the app, drawn in the company look. All sizes go in as design pixels.
#pragma once
#include <cmath>
#include <string>
#include <vector>

#include "core/stream.h"
#include "ui/theme.h"

namespace kk::ui {

// Set once per frame.
struct Look {
  Theme theme;
  float scale = 1;
  bool motion = true;
  double time = 0;
  ImFont* regular = nullptr;
  ImFont* semibold = nullptr;
  ImFont* mono = nullptr;
  ImFont* icons = nullptr;
  ImTextureID glow = 0;       // a soft round light, white with alpha
  bool settling = false;      // out: some transition isn't finished, draw another frame
};
extern Look look;
void loadFonts();  // for the window ImGui works for now

const char* stateName(State s);
std::string rateText(double kbps);

inline float px(float v) { return std::floor(v * look.scale + 0.5f); }

// Text. `size` in design pixels.
void text(const char* s, float size = 15, bool bold = false, bool second = false);
ImVec2 textSize(const char* s, float size, bool bold = false, ImFont* font = nullptr);
void drawText(ImDrawList* d, ImVec2 pos, const std::string& s, float size, const ImVec4& color, bool bold = false, float maxWidth = 0, ImFont* font = nullptr);
void drawIcon(ImDrawList* d, ImVec2 center, const char* icon, float size, const ImVec4& color);
void drawGlow(ImDrawList* d, ImVec2 center, float radius, const ImVec4& color);

// A soft light around a box.
void glowBox(ImDrawList* d, ImVec2 a, ImVec2 b, float rounding, const ImVec4& color, float strength);

// Goes from 0 to 1 and back smoothly, per id.
float ease(ImGuiID id, bool on, float seconds = 0.14f);

enum class Style { Primary, Plain, Quiet };
bool button(const char* id, const char* icon, const char* label, ImVec2 size, Style style = Style::Plain, bool enabled = true);
bool iconButton(const char* id, const char* icon, const char* tip, float size = 36, bool chosen = false);
bool toggle(const char* id, bool* on);
// A line that opens and closes what is below it; returns whether that is open.
bool disclosure(const char* label, bool* open);
// Equal parts next to each other; returns true when the choice changed.
bool segments(const char* id, const std::vector<const char*>& labels, int* chosen, float width);
bool combo(const char* id, const std::vector<std::pair<std::string, std::string>>& options, std::string* value, float width);
bool number(const char* id, int* value, int min, int max, const char* unit, float width, int step = 1);
bool textField(const char* id, std::string* value, const char* hint, float width);
bool menuItem(const char* icon, const char* label, bool checked = false, bool enabled = true);

}  // namespace kk::ui

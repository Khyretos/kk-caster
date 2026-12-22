// The icon next to the clock.
#pragma once
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace kk {

struct TrayItem {
  int id = 0;  // 0 is a line between items
  std::string label;
};
struct TrayIcon {  // 8-bit RGBA, square
  int size = 0;
  std::vector<unsigned char> rgba;
};

class Tray {
 public:
  virtual ~Tray() = default;
  // False when this desktop has nowhere to show it. Then the window must not hide.
  virtual bool visible() const = 0;
  virtual void update(const std::vector<TrayItem>& menu, const std::string& tooltip, const std::vector<TrayIcon>& icon) = 0;
};

// Both functions are called on the main thread.
std::unique_ptr<Tray> makeTray(std::function<void()> clicked, std::function<void(int id)> chosen);

// True when this is the only one running. Otherwise it asks the other one to show its window.
bool claimSingleInstance(std::function<void()> show);
void notify(const std::string& title, const std::string& text);

}  // namespace kk

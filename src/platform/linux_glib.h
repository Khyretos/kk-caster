// D-Bus needs a GLib loop. It has its own thread, so the window never waits for the desktop.
#pragma once
#include <functional>

namespace kk {
void onGlib(std::function<void()> f);
void stopGlib();
}  // namespace kk

#include "platform/linux_glib.h"

#include <glib.h>

#include <mutex>
#include <thread>

namespace kk {
namespace {
std::mutex gMutex;
GMainLoop* gLoop = nullptr;
std::thread& gThread = *new std::thread;  // never destroyed: when the desktop goes away, Xlib calls exit()
}  // namespace

void onGlib(std::function<void()> f) {
  {
    std::lock_guard lock(gMutex);
    if (!gLoop) {
      gLoop = g_main_loop_new(nullptr, FALSE);
      gThread = std::thread([] { g_main_loop_run(gLoop); });
    }
  }
  g_idle_add_full(
      G_PRIORITY_DEFAULT,
      [](gpointer p) -> gboolean {
        (*static_cast<std::function<void()>*>(p))();
        return G_SOURCE_REMOVE;
      },
      new std::function<void()>(std::move(f)), [](gpointer p) { delete static_cast<std::function<void()>*>(p); });
}

void stopGlib() {
  if (!gLoop) return;
  onGlib([] { g_main_loop_quit(gLoop); });
  gThread.join();
  g_main_loop_unref(gLoop);
  gLoop = nullptr;
}
}  // namespace kk

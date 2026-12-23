#include <mutex>

#include "platform/platform.h"

namespace kk {
namespace {
std::mutex gMutex;
std::vector<std::function<void()>> gQueue;
std::function<void()> gWake;
}  // namespace

void setWaker(std::function<void()> w) {
  std::lock_guard lock(gMutex);
  gWake = std::move(w);
}

void wake() {
  std::lock_guard lock(gMutex);
  if (gWake) gWake();
}

void post(std::function<void()> f) {
  std::lock_guard lock(gMutex);
  gQueue.push_back(std::move(f));
  if (gWake) gWake();
}

void runPosted() {
  std::vector<std::function<void()>> now;
  {
    std::lock_guard lock(gMutex);
    now.swap(gQueue);
  }
  for (auto& f : now) f();
}
}  // namespace kk

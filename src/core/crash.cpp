#include "core/crash.h"

#ifdef _WIN32

#include <cstdlib>
#include <filesystem>
#include <fstream>

#include <windows.h>

namespace kk {
namespace {
std::filesystem::path gMark;
}

// GLib ends the program without any signal here. So a mark is there while the program runs, with the
// moment the computer started: after a power cut that moment is another one, and nothing crashed.
bool crashedLastTime(const std::string& dir) {
  gMark = std::filesystem::path(std::u8string(dir.begin(), dir.end())) / "running";
  FILETIME t;
  GetSystemTimeAsFileTime(&t);
  const long long now = static_cast<long long>((static_cast<unsigned long long>(t.dwHighDateTime) << 32 | t.dwLowDateTime) / 10'000'000);
  const long long boot = now - static_cast<long long>(GetTickCount64() / 1000);
  long long before = 0;
  std::ifstream(gMark) >> before;
  std::ofstream(gMark, std::ios::trunc) << boot;
  std::atexit(closedNormally);
  return before && std::llabs(before - boot) < 120;
}

void closedNormally() {
  std::error_code none;
  if (!gMark.empty()) std::filesystem::remove(gMark, none);
}

}  // namespace kk

#else

#include <fcntl.h>
#include <signal.h>
#include <unistd.h>

namespace kk {
namespace {
char gMark[4096];
}

bool crashedLastTime(const std::string& dir) {
  const std::string mark = dir + "/crashed";
  const bool crashed = unlink(mark.c_str()) == 0;
  if (mark.size() >= sizeof gMark) return crashed;
  mark.copy(gMark, mark.size());
  struct sigaction a{};
  // Only calls that are allowed in the middle of a crash. Afterwards the system handles it as always.
  a.sa_handler = [](int sig) {
    const int f = open(gMark, O_WRONLY | O_CREAT | O_CLOEXEC, 0600);
    if (f >= 0) close(f);
    raise(sig);
  };
  a.sa_flags = SA_RESETHAND | SA_NODEFER;
  for (int sig : {SIGSEGV, SIGABRT, SIGBUS, SIGILL, SIGFPE, SIGTRAP}) sigaction(sig, &a, nullptr);
  return crashed;
}

void closedNormally() {}

}  // namespace kk

#endif

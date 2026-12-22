#include "core/log.h"

#include <glib.h>
#include <glib/gstdio.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>

namespace kk {
namespace {
std::mutex gMutex;
std::ofstream gFile;  // not a FILE* from g_fopen: on Windows GLib has a C library of its own
std::string gPath;
long gSize = 0;
constexpr long kMax = 1 << 20;

std::filesystem::path file() { return std::u8string(gPath.begin(), gPath.end()); }

void reopen() {
  gFile.close();
  g_rename(gPath.c_str(), (gPath + ".1").c_str());
  gFile.open(file(), std::ios::trunc);
  gSize = 0;
}
}  // namespace

void logOpen(const std::string& dir) {
  std::lock_guard lock(gMutex);
  g_mkdir_with_parents(dir.c_str(), 0700);
  gPath = dir + G_DIR_SEPARATOR_S + "kk-caster.log";
  gFile.open(file(), std::ios::app);
  std::error_code none;
  const auto size = std::filesystem::file_size(file(), none);
  gSize = none ? 0 : static_cast<long>(size);
}

void logf(const char* format, ...) {
  va_list ap;
  va_start(ap, format);
  gchar* text = g_strdup_vprintf(format, ap);
  va_end(ap);
  GDateTime* now = g_date_time_new_now_local();
  gchar* when = g_date_time_format(now, "%F %T");
  std::fprintf(stderr, "%s %s\n", when, text);
  {
    std::lock_guard lock(gMutex);
    if (gFile.is_open()) {
      if (gSize > kMax) reopen();
      gFile << when << ' ' << text << std::endl;
      gSize += static_cast<long>(std::strlen(text)) + 21;
    }
  }
  g_free(when);
  g_date_time_unref(now);
  g_free(text);
}

std::string logPath() { return gPath; }
}  // namespace kk

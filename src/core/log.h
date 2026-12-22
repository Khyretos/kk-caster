// A small log file, so there is something to look at when a stream misbehaves.
#pragma once
#include <string>

namespace kk {
void logOpen(const std::string& dir);
void logf(const char* format, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 1, 2)))
#endif
    ;
std::string logPath();
}  // namespace kk

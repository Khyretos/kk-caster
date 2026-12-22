// Remembers a crash until the next start, so that a stream that crashes the program can't do so at every start.
#pragma once
#include <string>

namespace kk {

// Call once, early. True when the program crashed last time; from here on it is watched again.
bool crashedLastTime(const std::string& dir);
// The program or the whole computer is closing in the usual way.
void closedNormally();

}  // namespace kk

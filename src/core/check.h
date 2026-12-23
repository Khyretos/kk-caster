// The test mode: one stream without a window, for trying a connection between two computers.
#pragma once
#include <string>
#include <vector>

namespace kk {

extern const char* const kCheckHelp;
// `args`: what follows --test. Prints what it measured as JSON. Returns 0 when it worked, 1 when it
// didn't, 2 when the question makes no sense.
int runCheck(const std::vector<std::string>& args);

}  // namespace kk

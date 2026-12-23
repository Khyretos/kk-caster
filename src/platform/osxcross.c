// Clang on a Mac has this function built in ("is this macOS 14 or newer?"); clang on Linux doesn't.
// Only used when the macOS version is built with cmake/osxcross.cmake.
#include <stdbool.h>
#include <stdint.h>

struct Version { uint32_t platform, version; };
extern bool _availability_version_check(uint32_t count, struct Version* versions);

int32_t __isPlatformVersionAtLeast(uint32_t platform, uint32_t major, uint32_t minor, uint32_t patch) {
    struct Version v = {platform, major << 16 | minor << 8 | patch};
    return _availability_version_check(1, &v);
}

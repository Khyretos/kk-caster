#!/bin/sh
# Runs all tests and tells how much of our own code they ran. Fails below 85% of the lines.
#   tools/coverage.sh [build folder]
# Needs packaging/ubuntu-packages.txt and packaging/ubuntu-test-packages.txt, and KK_LIBS: the folder
# that tools/build-libraries.sh made, when the GStreamer of the system is older than 1.28.
set -eu
cd "$(dirname "$0")/.."
build=${1:-build-coverage}
least=${KK_LEAST:-85}
if [ -n "${KK_LIBS:-}" ]; then
  export PKG_CONFIG_PATH="$KK_LIBS/lib/pkgconfig" PATH="$KK_LIBS/bin:$PATH" LD_LIBRARY_PATH="$KK_LIBS/lib"
  export GST_PLUGIN_SYSTEM_PATH_1_0="$KK_LIBS/lib/gstreamer-1.0" GST_REGISTRY_1_0="$PWD/$build-plugins.bin"
  export GST_PLUGIN_SCANNER_1_0="$KK_LIBS/libexec/gstreamer-1.0/gst-plugin-scanner"
  export PIPEWIRE_MODULE_DIR="$KK_LIBS/lib/pipewire-0.3" SPA_PLUGIN_DIR="$KK_LIBS/lib/spa-0.2" PIPEWIRE_CONFIG_DIR="$KK_LIBS/share/pipewire"
fi
cmake -S . -B "$build" -G Ninja -DKK_COVERAGE=ON -DKK_SESSION_TESTS=ON ${KK_CMAKE:-}
cmake --build "$build"
find "$build" -name '*.gcda' -delete
tests/session.sh ctest --test-dir "$build" --output-on-failure -j "$(nproc)"
# Every file in src/ counts, except icons.h and osxcross.c: a list of names, and a function only
# the macOS linker asks for. What is only compiled for Windows or macOS can't be counted on Linux.
gcovr --root . --filter 'src/' --exclude 'src/ui/icons.h' --exclude 'src/platform/osxcross.c' --object-directory "$build" \
  --exclude-throw-branches --merge-mode-functions=merge-use-line-0 --gcov-ignore-errors=no_working_dir_found \
  --print-summary --txt "$build/coverage.txt" --html-details "$build/coverage.html" --fail-under-line "$least" || { cat "$build/coverage.txt"; exit 1; }
cat "$build/coverage.txt"
echo "Only compiled for other systems, so not counted: $(grep -c . src/platform/osxcross.c) lines of osxcross.c and the #ifdef _WIN32 / __APPLE__ parts of $(grep -lE '#if.*(_WIN32|__APPLE__)' -r src | tr '\n' ' ')"

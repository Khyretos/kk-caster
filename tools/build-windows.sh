#!/usr/bin/env bash
# Builds the portable Windows version on Linux: a folder and a zip with everything in it.
#
#   tools/build-windows.sh [output folder, default dist]
#
# Needs: mingw-w64 (posix threads), cmake, ninja, python3 with pip, zip, and the GStreamer headers
# (libgstreamer1.0-dev and libgstreamer-plugins-base1.0-dev on Debian and Ubuntu).
# The Windows libraries are GStreamer's own, from PyPI: fixed versions, checked by hash.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
out=$(realpath -m "${1:-$root/dist}")
work=${KK_WORK:-$root/build-windows}
gst=$work/gst
cross=x86_64-w64-mingw32
version=$(sed -n 's/^project(kk-caster VERSION \([0-9.]*\).*/\1/p' "$root/CMakeLists.txt")

# ---- GStreamer for Windows ----
if [ ! -d "$gst/bin" ]; then
  mkdir -p "$work/wheels" "$work/unpacked" "$gst"
  python3 -m pip download --quiet --no-deps --require-hashes --only-binary=:all: --platform win_amd64 --python-version 3.13 \
    -d "$work/wheels" -r "$root/tools/windows-requirements.txt"
  for w in "$work"/wheels/*.whl; do python3 -m zipfile -e "$w" "$work/unpacked"; done
  for d in "$work"/unpacked/*.data/purelib/*/; do cp -r --update=none "$d". "$gst/"; done
fi

# ---- Headers: those of this Linux, with the few differences of 64-bit Windows ----
inc=$work/include
rm -rf "$inc" "$work/pkgconfig"
mkdir -p "$inc" "$work/pkgconfig"
cp -r "$(pkg-config --variable=includedir gstreamer-1.0)/gstreamer-1.0" "$(pkg-config --variable=includedir glib-2.0)/glib-2.0" "$inc/"
python3 - "$(pkg-config --variable=libdir glib-2.0)/glib-2.0/include/glibconfig.h" "$inc/glib-2.0/glibconfig.h" <<'PY'
import re, sys
s = open(sys.argv[1]).read()
for a, b in [
    ("typedef signed long gint64;", "typedef signed long long gint64;"),
    ("typedef unsigned long guint64;", "typedef unsigned long long guint64;"),
    ("(val##L)", "(val##LL)"), ("(val##UL)", "(val##ULL)"),
    ('G_GINT64_MODIFIER "l"', 'G_GINT64_MODIFIER "ll"'), ('G_GINT64_FORMAT "li"', 'G_GINT64_FORMAT "lli"'),
    ('G_GUINT64_FORMAT "lu"', 'G_GUINT64_FORMAT "llu"'),
    ("GLIB_SIZEOF_LONG   8", "GLIB_SIZEOF_LONG   4"),
    ("typedef signed long gssize;", "typedef signed long long gssize;"),
    ("typedef unsigned long gsize;", "typedef unsigned long long gsize;"),
    ('G_GSIZE_MODIFIER "l"', 'G_GSIZE_MODIFIER "ll"'), ('G_GSSIZE_MODIFIER "l"', 'G_GSSIZE_MODIFIER "ll"'),
    ('G_GSIZE_FORMAT "lu"', 'G_GSIZE_FORMAT "llu"'), ('G_GSSIZE_FORMAT "li"', 'G_GSSIZE_FORMAT "lli"'),
    ("G_MAXSIZE\tG_MAXULONG", "G_MAXSIZE\tG_MAXUINT64"), ("G_MINSSIZE\tG_MINLONG", "G_MINSSIZE\tG_MININT64"),
    ("G_MAXSSIZE\tG_MAXLONG", "G_MAXSSIZE\tG_MAXINT64"), ('G_POLLFD_FORMAT "%d"', 'G_POLLFD_FORMAT "%#llx"'),
    ("(glong) (p)", "(gint64) (p)"), ("(gulong) (p)", "(guint64) (p)"),
    ("(glong) (i)", "(gint64) (i)"), ("(gulong) (u)", "(guint64) (u)"),
    ("typedef signed long gintptr;", "typedef signed long long gintptr;"),
    ("typedef unsigned long guintptr;", "typedef unsigned long long guintptr;"),
    ("#define G_OS_UNIX", "#define G_OS_WIN32\n#define G_PLATFORM_WIN32"),
    ("#define G_THREADS_IMPL_POSIX", "#define G_THREADS_IMPL_WIN32"),
    ("GINT64_TO_LE (val))\n#define GULONG_TO_LE", "GINT32_TO_LE (val))\n#define GULONG_TO_LE"),
    ("typedef int GPid;", "typedef void * GPid;"),
    ("GLIB_SYSDEF_AF_INET6 10", "GLIB_SYSDEF_AF_INET6 23"),
    ("#define G_DIR_SEPARATOR '/'", "#define G_DIR_SEPARATOR '\\\\'"), ('G_DIR_SEPARATOR_S "/"', 'G_DIR_SEPARATOR_S "\\\\"'),
    ("G_SEARCHPATH_SEPARATOR ':'", "G_SEARCHPATH_SEPARATOR ';'"), ('G_SEARCHPATH_SEPARATOR_S ":"', 'G_SEARCHPATH_SEPARATOR_S ";"'),
]:
    if a not in s:
        sys.exit("glibconfig.h changed, no longer found: " + a)
    s = s.replace(a, b)
open(sys.argv[2], "w").write(s)
PY
# The Linux packages leave this one out; nothing of it is used here
printf '#pragma once\n#include <glib/gtypes.h>\n' >"$inc/glib-2.0/glib/gwin32.h"
pc() { printf 'Name: %s\nDescription: %s\nVersion: %s\nCflags: -I%s -I%s\nLibs: %s\n' "$1" "$1" "$2" "$inc/gstreamer-1.0" "$inc/glib-2.0" "$3" >"$work/pkgconfig/$1.pc"; }
dll() { printf -- "$gst/bin/%s " "$@"; }
pc glib-2.0 2.80.0 "$(dll gobject-2.0-0.dll glib-2.0-0.dll)"
pc gstreamer-1.0 1.28.0 "$(dll gstreamer-1.0-0.dll gstbase-1.0-0.dll)"
pc gstreamer-app-1.0 1.28.0 "$(dll gstapp-1.0-0.dll)"
pc gstreamer-video-1.0 1.28.0 "$(dll gstvideo-1.0-0.dll)"

cat >"$work/toolchain.cmake" <<T
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_C_COMPILER $cross-gcc-posix)
set(CMAKE_CXX_COMPILER $cross-g++-posix)
set(CMAKE_RC_COMPILER $cross-windres)
set(CMAKE_EXE_LINKER_FLAGS_INIT "-static -s")
T
PKG_CONFIG_LIBDIR=$work/pkgconfig cmake -S "$root" -B "$work/app" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE="$work/toolchain.cmake"
cmake --build "$work/app"

# ---- The folder: the program, the plugins it uses, and the libraries those need ----
dir=$out/KK-Caster-$version-windows
rm -rf "$dir"
mkdir -p "$dir/plugins" "$dir/licences"
cp "$work/app/kk-caster.exe" "$dir/KK Caster.exe"
cp "$root/LICENSE" "$dir/licences/KK-Caster-GPL-3.0.txt"
cp "$root/THIRD-PARTY.md" "$root"/assets/fonts/*.txt "$dir/licences/"
cat >"$dir/licences/GStreamer.txt" <<'T'
The DLL files next to the program and in "plugins" are GStreamer 1.28 and the libraries it uses, unchanged,
as published by the GStreamer project on https://pypi.org/project/gstreamer-bundle/

GStreamer, GLib and FFmpeg: LGPL. x264: GPL. OpenH264: BSD, by Cisco. Opus: BSD.
Source code and licence texts: https://gstreamer.freedesktop.org/src/ and
https://gitlab.freedesktop.org/gstreamer/cerbero
T
for p in coreelements app typefindfunctions udp rtp rtpmanager videoconvertscale videorate videoparsersbad audioparsers \
  audioconvert audioresample level opus libav x264 openh264 nvcodec amfcodec qsv mediafoundation d3d11 winscreencap wasapi2 \
  videotestsrc audiotestsrc; do
  cp "$gst/lib/gstreamer-1.0/gst$p.dll" "$dir/plugins/"
done
python3 - "$gst/bin" "$dir" <<'PY'
import os, shutil, subprocess, sys
src, out = sys.argv[1:]
have = {f.lower(): f for f in os.listdir(src)}
todo = [os.path.join(d, f) for d, _, fs in os.walk(out) for f in fs if f.endswith((".exe", ".dll"))]
while todo:
    text = subprocess.run(["x86_64-w64-mingw32-objdump", "-p", todo.pop()], capture_output=True, text=True, check=True).stdout
    for line in text.splitlines():
        name = line.partition("DLL Name:")[2].strip().lower()
        if name in have and not os.path.exists(os.path.join(out, have[name])):
            shutil.copy(os.path.join(src, have[name]), out)
            todo.append(os.path.join(out, have[name]))
PY
(cd "$out" && rm -f "KK-Caster-$version-windows.zip" && zip -qr9 "KK-Caster-$version-windows.zip" "KK-Caster-$version-windows")
du -sh "$dir" "$out/KK-Caster-$version-windows.zip"

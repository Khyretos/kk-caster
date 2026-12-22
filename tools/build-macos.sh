#!/usr/bin/env bash
# Builds the macOS version on Linux: one app for Apple and Intel processors, zipped.
#
#   tools/build-macos.sh [output folder, default dist]
#
# Needs: osxcross (its folder in OSXCROSS, default /osxcross), clang, cmake, ninja, python3 with pip, curl, zip, and the
# GStreamer headers (libgstreamer1.0-dev and libgstreamer-plugins-base1.0-dev on Debian and Ubuntu).
# The macOS libraries are GStreamer's own, from PyPI: fixed versions, checked by hash.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
out=$(realpath -m "${1:-$root/dist}")
work=${KK_WORK:-$root/build-macos}
osxcross=${OSXCROSS:-/osxcross}
gst=$work/gst
version=$(sed -n 's/^project(kk-caster VERSION \([0-9.]*\).*/\1/p' "$root/CMakeLists.txt")
sign_url=https://github.com/indygreg/apple-platform-rs/releases/download/apple-codesign%2F0.29.0/apple-codesign-0.29.0-x86_64-unknown-linux-musl.tar.gz
sign_hash=dbe85cedd8ee4217b64e9a0e4c2aef92ab8bcaaa41f20bde99781ff02e600002
export PATH=$osxcross/bin:$PATH LD_LIBRARY_PATH=$osxcross/lib MACOSX_DEPLOYMENT_TARGET=11.0

# ---- GStreamer for macOS, and the tool that signs the app ----
if [ ! -d "$gst/lib" ]; then
  mkdir -p "$work/wheels" "$work/unpacked" "$gst"
  python3 -m pip download --quiet --no-deps --require-hashes --only-binary=:all: --platform macosx_10_13_universal2 \
    --python-version 3.13 -d "$work/wheels" -r "$root/tools/macos-requirements.txt"
  for w in "$work"/wheels/*.whl; do python3 -m zipfile -e "$w" "$work/unpacked"; done
  for d in "$work"/unpacked/*.data/purelib/*/; do cp -r --update=none "$d". "$gst/"; done
fi
if [ ! -x "$work/rcodesign" ]; then
  curl -fsSL --retry 3 -o "$work/sign.tar.gz" "$sign_url"
  echo "$sign_hash  $work/sign.tar.gz" | sha256sum -c --quiet
  tar -xzf "$work/sign.tar.gz" -C "$work" --strip-components=1 --wildcards '*/rcodesign'
fi

# ---- Headers: those of this Linux, the sizes of all types are the same ----
inc=$work/include
rm -rf "$inc" "$work/pkgconfig"
mkdir -p "$inc" "$work/pkgconfig"
cp -r "$(pkg-config --variable=includedir gstreamer-1.0)/gstreamer-1.0" "$(pkg-config --variable=includedir glib-2.0)/glib-2.0" "$inc/"
sed 's/GLIB_SYSDEF_AF_INET6 10/GLIB_SYSDEF_AF_INET6 30/' "$(pkg-config --variable=libdir glib-2.0)/glib-2.0/include/glibconfig.h" >"$inc/glib-2.0/glibconfig.h"
# The Linux packages leave this one out; SDL already runs the main loop of macOS here
printf '#pragma once\n' >"$inc/gstreamer-1.0/gst/gstmacos.h"
pc() { printf 'Name: %s\nDescription: %s\nVersion: %s\nCflags: -I%s -I%s\nLibs: %s\n' "$1" "$1" "$2" "$inc/gstreamer-1.0" "$inc/glib-2.0" "$3" >"$work/pkgconfig/$1.pc"; }
lib() { printf -- "$gst/lib/lib%s.dylib " "$@"; }
pc glib-2.0 2.80.0 "$(lib gobject-2.0.0 glib-2.0.0)"
pc gstreamer-1.0 1.28.0 "$(lib gstreamer-1.0.0 gstbase-1.0.0)"
pc gstreamer-app-1.0 1.28.0 "$(lib gstapp-1.0.0)"
pc gstreamer-video-1.0 1.28.0 "$(lib gstvideo-1.0.0)"

for arch in arm64 x86_64; do
  PKG_CONFIG_LIBDIR=$work/pkgconfig cmake -S "$root" -B "$work/$arch" -G Ninja -DCMAKE_BUILD_TYPE=Release -DKK_TESTS=OFF \
    -DCMAKE_TOOLCHAIN_FILE="$root/cmake/osxcross.cmake" -DOSXCROSS="$osxcross" -DKK_ARCH=$arch \
    -DCMAKE_BUILD_RPATH=@executable_path/../Frameworks -DCMAKE_BUILD_RPATH_USE_ORIGIN=OFF
  cmake --build "$work/$arch"
done

# ---- The app: the program, the plugins it uses, and the libraries those need ----
app="$work/KK Caster.app"
rm -rf "$app"
cp -r "$work/arm64/kk-caster.app" "$app"
lipo -create "$work"/{arm64,x86_64}/kk-caster.app/Contents/MacOS/kk-caster -output "$app/Contents/MacOS/kk-caster"
res=$app/Contents/Resources
mkdir -p "$res/plugins" "$res/licences" "$app/Contents/Frameworks"
cp "$root/packaging/kk-caster.icns" "$res/"
cp "$root/LICENSE" "$res/licences/KK-Caster-GPL-3.0.txt"
cp "$root/THIRD-PARTY.md" "$root"/assets/fonts/*.txt "$res/licences/"
for p in coreelements app typefindfunctions udp rtp rtpmanager videoconvertscale videorate videoparsersbad audioparsers \
  audioconvert audioresample level opus libav x264 openh264 applemedia osxaudio videotestsrc audiotestsrc; do
  cp "$gst/lib/gstreamer-1.0/libgst$p.dylib" "$res/plugins/"
done
python3 - "$gst/lib" "$app/Contents" "$(ls "$osxcross"/bin/arm64-apple-darwin*-otool | head -1)" <<'PY'
import os, shutil, subprocess, sys
src, contents, otool = sys.argv[1:]
frameworks = os.path.join(contents, "Frameworks")
plugins = os.path.join(contents, "Resources", "plugins")
todo = [os.path.join(contents, "MacOS", "kk-caster")] + [os.path.join(plugins, f) for f in os.listdir(plugins)]
while todo:
    file = todo.pop()
    text = subprocess.run([otool, "-L", file], capture_output=True, text=True, check=True).stdout
    for line in text.splitlines():
        path = line.strip().split(" (")[0]
        name = os.path.basename(path)
        if not path.startswith("@rpath/") or name == os.path.basename(file):  # of the system, or the library itself
            continue
        if not os.path.exists(os.path.join(src, name)):
            sys.exit(f"{name} is missing in the GStreamer download")
        if not os.path.exists(os.path.join(frameworks, name)):
            shutil.copy(os.path.join(src, name), frameworks)
            todo.append(os.path.join(frameworks, name))
PY
# Not a paid Apple signature, only the seal that Apple processors ask for
"$work/rcodesign" sign "$app" >/dev/null
mkdir -p "$out"
(cd "$work" && rm -f "$out/KK-Caster-$version-macos.zip" && zip -qry9 "$out/KK-Caster-$version-macos.zip" "KK Caster.app")
du -sh "$app" "$out/KK-Caster-$version-macos.zip"

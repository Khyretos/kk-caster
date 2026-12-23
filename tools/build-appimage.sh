#!/usr/bin/env bash
# Builds the portable Linux version (AppImage): one file that needs nothing installed.
#
#   tools/build-appimage.sh [output folder, default dist]
#
# Runs on Ubuntu 24.04 with the packages of packaging/ubuntu-packages.txt. With Docker, packaging/build.sh does it all.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
out=$(realpath -m "${1:-$root/dist}")
work=${KK_WORK:-$root/build-appimage}
runtime_url=https://github.com/AppImage/type2-runtime/releases/download/20251108/runtime-x86_64
runtime_hash=2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d
version=$(sed -n 's/^project(kk-caster VERSION \([0-9.]*\).*/\1/p' "$root/CMakeLists.txt")

libs=${KK_LIBS:-$work/libs}
KK_WORK= "$root/tools/build-libraries.sh" "$libs"  # which clears its own work folder, not this one
export PKG_CONFIG_PATH=$libs/lib/pkgconfig LD_LIBRARY_PATH=$libs/lib

cmake -S "$root" -B "$work/app" -G Ninja -DCMAKE_BUILD_TYPE=Release -DKK_TESTS=OFF
cmake --build "$work/app"

dir=$work/AppDir
rm -rf "$dir"
DESTDIR="$dir" cmake --install "$work/app" --prefix /usr --strip >/dev/null
app=$dir/usr/bin
plugins=$(pkg-config --variable=pluginsdir gstreamer-1.0)
mkdir -p "$app/plugins" "$app/lib" "$app/host-first"
for p in coreelements app typefindfunctions udp rtp rtpmanager videoconvertscale videorate videoparsersbad audioparsers \
  audioconvert audioresample level opus libav x264 openh264 va nvcodec qsv pulseaudio pipewire ximagesrc \
  videotestsrc audiotestsrc; do
  cp "$plugins/libgst$p.so" "$app/plugins/"
done
cp "$(pkg-config --variable=pluginscannerdir gstreamer-1.0)/gst-plugin-scanner" "$app/"
# The PipeWire client works with older and newer PipeWire servers alike
mkdir -p "$app/pipewire/modules" "$app/pipewire/spa"
for m in rt protocol-native client-node client-device adapter metadata session-manager; do
  cp "$libs/lib/pipewire-0.3/libpipewire-module-$m.so" "$app/pipewire/modules/"
done
cp -r "$libs"/lib/spa-0.2/{support,audioconvert,videoconvert} "$app/pipewire/spa/"
cp "$libs/share/pipewire/client.conf" "$app/pipewire/"

# Every library those need goes along, in one of two ways:
# - most are ours and are always used;
# - "host-first" ones are shared with the drivers, the window system or the sound server of the computer.
#   Its own copy fits those, so ours only helps out when it has none (see AppRun).
python3 - "$app" <<'PY'
import os, re, shutil, subprocess, sys
app = sys.argv[1]
never = re.compile(r"(ld-linux.*|libc|libm|libdl|librt|libpthread|libresolv|libutil|libnsl|libanl|libGL|libEGL|libGLX|libGLdispatch|libOpenGL|libgbm)\.so.*")
host_first = re.compile(r"(libva|libva-.*|libdrm|libdrm_.*|libX.*|libxcb.*|libwayland-.*|libpulse.*|libasound|libOpenCL|libvdpau|libudev|libsystemd|libdbus-1"
                        # used by the drivers and the sound server as well, and newer ones always fit older programs
                        r"|libstdc\+\+|libgcc_s|libz|libzstd|liblzma|liblz4|libbz2|libexpat|libxml2|libicu.*|libffi|libelf|libtinfo|libcap|libgcrypt|libgpg-error"
                        r"|libglib-2.0|libgobject-2.0|libgio-2.0|libgmodule-2.0|libpcre2-8|libmount|libblkid|libselinux|libssl|libcrypto"
                        r"|libsndfile|libFLAC|libopus|libogg|libvorbis.*|libmp3lame|libmpg123|libpng16|libjpeg|libfreetype|libfontconfig)\.so.*")
todo = [os.path.join(app, "kk-caster"), os.path.join(app, "gst-plugin-scanner")]
todo += [os.path.join(d, f) for part in ("plugins", "pipewire") for d, _, files in os.walk(os.path.join(app, part)) for f in files if f.endswith(".so")]
seen = set()
while todo:
    out = subprocess.run(["ldd", todo.pop()], capture_output=True, text=True).stdout
    if "not found" in out:
        sys.exit(out)
    for name, path in re.findall(r"^\s*(\S+) => (/\S+)", out, re.M):
        if name in seen or never.fullmatch(name):
            continue
        seen.add(name)
        # each host-first library has a folder of its own, so that AppRun can take them one by one
        own = "libpulse.so.0" if name.startswith("libpulsecommon") else name  # a part of libpulse
        folder = os.path.join(app, "host-first", own) if host_first.fullmatch(name) else os.path.join(app, "lib")
        os.makedirs(folder, exist_ok=True)
        shutil.copy(os.path.realpath(path), os.path.join(folder, name))
        todo.append(os.path.join(folder, name))
PY
find "$app/lib" "$app/host-first" "$app/plugins" "$app/pipewire" -name '*.so*' -type f -exec strip --strip-unneeded {} + 2>/dev/null || true
patchelf --set-rpath '$ORIGIN/lib' "$app/kk-caster" "$app/gst-plugin-scanner"
patchelf --set-rpath '$ORIGIN/../lib' "$app"/plugins/*.so
patchelf --set-rpath '$ORIGIN/../../lib' "$app"/pipewire/modules/*.so
patchelf --set-rpath '$ORIGIN/../../../lib' "$app"/pipewire/spa/*/*.so
for l in "$app"/lib/*; do patchelf --set-rpath '$ORIGIN' "$l"; done
for l in "$app"/host-first/*/*; do patchelf --set-rpath '$ORIGIN:$ORIGIN/../../lib' "$l"; done

mkdir -p "$dir/usr/share/licenses/kk-caster"
cp "$root/LICENSE" "$root/THIRD-PARTY.md" "$root"/assets/fonts/*.txt "$dir/usr/share/licenses/kk-caster/"
cp "$libs"/licences/* "$dir/usr/share/licenses/kk-caster/"
# The licence of every other library that went along, as Ubuntu ships them
for l in "$app"/lib/* "$app"/plugins/* "$app"/host-first/*/*; do
  p=$(dpkg -S "*/$(basename "$l")" 2>/dev/null | head -1 | cut -d: -f1) || true
  [ -n "$p" ] && [ -f "/usr/share/doc/$p/copyright" ] && cp --update=none "/usr/share/doc/$p/copyright" "$dir/usr/share/licenses/kk-caster/$p.txt" || true
done
cp "$dir/usr/share/applications/kk-caster.desktop" "$root/assets/icons/kk-caster.svg" "$dir/"
cp "$root/assets/icons/256.png" "$dir/.DirIcon"
cp "$root/packaging/AppRun" "$dir/AppRun"
chmod +x "$dir/AppRun"

# An AppImage is a small starter followed by the folder, packed
[ -f "$work/runtime" ] || curl -fsSL -o "$work/runtime" "$runtime_url"
echo "$runtime_hash  $work/runtime" | sha256sum -c --quiet
mkdir -p "$out"
rm -f "$work/app.squashfs"
mksquashfs "$dir" "$work/app.squashfs" -root-owned -noappend -no-progress -quiet -comp zstd -Xcompression-level 19
file=$out/KK-Caster-$version-x86_64.AppImage
cat "$work/runtime" "$work/app.squashfs" >"$file"
chmod +x "$file"
du -sh "$dir" "$file"

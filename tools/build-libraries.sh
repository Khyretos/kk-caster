#!/usr/bin/env bash
# Builds GStreamer and the PipeWire client for the Linux version, with only the parts KK Caster uses.
#
#   tools/build-libraries.sh <folder to put them in>
#
# Ubuntu 24.04 has GStreamer 1.24. Its graphics card encoder and screen capture crash with current drivers and desktops.
# Fixed versions, checked by hash. Does nothing when the folder already holds these versions.
set -euo pipefail
prefix=$(realpath -m "$1")
work=${KK_WORK:-$prefix-build}
gst=1.28.10 gst_hash=86303cf683ca70189b8dc5e10dbb22e4faa281e8ec14155a476228cd820f6d54
pw=1.6.12 pw_hash=73dd5d5c7e67993d33de0930df5189bd5cb8883d8e3c81ab7866b1370f029eb3
meson_version=1.13.1 meson_hash=a00d772ab99f1388b360f9641563927261b27856f61d0f34e3efee791967acf7
done="gstreamer $gst, pipewire $pw, recipe $(sha256sum "$0" | cut -c1-16)"
[ "$(cat "$prefix/built" 2>/dev/null)" = "$done" ] && exit
rm -rf "$prefix" "$work"
mkdir -p "$work" "$prefix"

get() {  # name, address, hash
  curl -fsSL --retry 3 -o "$work/$1.tar.gz" "$2"
  echo "$3  $work/$1.tar.gz" | sha256sum -c --quiet
  mkdir "$work/$1"
  tar -xzf "$work/$1.tar.gz" --strip-components=1 -C "$work/$1"
}
get gstreamer "https://github.com/GStreamer/gstreamer/archive/refs/tags/$gst.tar.gz" $gst_hash
get pipewire "https://github.com/PipeWire/pipewire/archive/refs/tags/$pw.tar.gz" $pw_hash
echo "meson==$meson_version --hash=sha256:$meson_hash" >"$work/meson.txt"
python3 -m pip download --quiet --no-deps --require-hashes --only-binary=:all: -d "$work" -r "$work/meson.txt"
python3 -m zipfile -e "$work"/meson-*.whl "$work/meson"
export PYTHONPATH=$work/meson  # ninja calls it as well
meson() { python3 -m mesonbuild.mesonmain "$@"; }

export LDFLAGS="-Wl,-rpath,$prefix/lib"  # the parts find each other, also next to an older GStreamer

# The documentation can't be left out by an option when introspection is off
sed -i "/^subdir('docs')/d" "$work"/gstreamer/subprojects/{gst-plugins-good,gst-plugins-bad,gst-plugins-ugly,gst-libav}/meson.build
on=()
for p in base:{app,audioconvert,audioresample,audiotestsrc,opus,typefind,videoconvertscale,videorate,videotestsrc,x11,xshm} \
  good:{audioparsers,level,pulse,rtp,rtpmanager,udp,ximagesrc,ximagesrc-xshm,ximagesrc-xfixes,ximagesrc-xdamage} \
  bad:{drm,udev,videoparsers,openh264,nvcodec,qsv,va} ugly:x264; do
  on+=("-Dgst-plugins-${p/:/:}=enabled")
done
meson setup "$work/gstreamer-out" "$work/gstreamer" --prefix="$prefix" --libdir=lib --buildtype=release --wrap-mode=nodownload \
  -Dauto_features=disabled -Dbase=enabled -Dgood=enabled -Dbad=enabled -Dugly=enabled -Dlibav=enabled -Dgpl=enabled -Dtools=enabled \
  -Dorc=enabled -Dorc-source=system "${on[@]}" >"$work/gstreamer.log" || { tail -30 "$work/gstreamer.log"; exit 1; }
ninja -C "$work/gstreamer-out" install >"$work/gstreamer.log" || { tail -30 "$work/gstreamer.log"; exit 1; }

export PKG_CONFIG_PATH=$prefix/lib/pkgconfig
meson setup "$work/pipewire-out" "$work/pipewire" --prefix="$prefix" --libdir=lib --buildtype=release --wrap-mode=nodownload \
  -Dauto_features=disabled -Dgstreamer=enabled -Dspa-plugins=enabled -Dsupport=enabled -Dsession-managers=[] \
  >"$work/pipewire.log" || { tail -30 "$work/pipewire.log"; exit 1; }
ninja -C "$work/pipewire-out" install >"$work/pipewire.log" || { tail -30 "$work/pipewire.log"; exit 1; }
mkdir "$prefix/licences"
cp "$work/gstreamer/LICENSE" "$prefix/licences/GStreamer.txt"
cp "$work/pipewire/COPYING" "$prefix/licences/PipeWire.txt"
rm -rf "$work"
echo "$done" >"$prefix/built"

#!/bin/sh
# Runs a command in a small desktop of its own: a message bus, PipeWire and its helpers, with no
# hardware. Nothing of the real desktop is touched, and everything is gone afterwards.
#   tests/session.sh ctest --test-dir build --output-on-failure
set -eu
if [ "${KK_TEST_SESSION:-}" != inside ]; then
  dir=$(mktemp -d)
  export KK_TEST_SESSION=inside XDG_RUNTIME_DIR="$dir" XDG_CONFIG_HOME="$dir/config" XDG_STATE_HOME="$dir/state" XDG_CACHE_HOME="${XDG_CACHE_HOME:-$HOME/.cache}"
  export PULSE_SERVER="unix:$dir/pulse/native"
  unset DISPLAY WAYLAND_DISPLAY PIPEWIRE_REMOTE
  chmod 700 "$dir"
  mkdir -p "$dir/config/wireplumber/bluetooth.lua.d" "$dir/config/wireplumber/wireplumber.conf.d" "$dir/state"
  # No Bluetooth: it needs a login session, which containers don't have. The first is for WirePlumber 0.4.
  : >"$dir/config/wireplumber/bluetooth.lua.d/90-enable-all.lua"
  echo 'wireplumber.profiles = { main = { hardware.bluetooth = disabled, support.logind = disabled } }' >"$dir/config/wireplumber/wireplumber.conf.d/no-bluetooth.conf"
  status=0
  dbus-run-session -- "$0" "$@" || status=$?
  rm -rf "$dir"
  exit $status
fi

# Each one starts again when it ends, so that a test can restart the sound system. The libraries
# under test are not for them.
keep() {
  while [ -d "$XDG_RUNTIME_DIR/on" ]; do
    env -u LD_LIBRARY_PATH -u SPA_PLUGIN_DIR -u PIPEWIRE_MODULE_DIR -u PIPEWIRE_CONFIG_DIR "$1" >>"$XDG_RUNTIME_DIR/$1.log" 2>&1 &
    echo $! >"$XDG_RUNTIME_DIR/$1.pid"
    wait $! || true
    sleep 0.2
  done
}
mkdir "$XDG_RUNTIME_DIR/on"
keep pipewire &
for i in $(seq 50); do [ -S "$XDG_RUNTIME_DIR/pipewire-0" ] && break; sleep 0.1; done
keep wireplumber &
keep pipewire-pulse &
for i in $(seq 100); do pactl info >/dev/null 2>&1 && break; sleep 0.1; done
pactl load-module module-null-sink sink_name=kktest >/dev/null

status=0
"$@" || status=$?
rmdir "$XDG_RUNTIME_DIR/on"
for p in pipewire-pulse wireplumber pipewire; do kill "$(cat "$XDG_RUNTIME_DIR/$p.pid")" 2>/dev/null || true; done
wait
exit $status

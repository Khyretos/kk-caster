<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/branding/banner-dark.png">
    <img src="docs/branding/banner-light.png" alt="KK Caster: Your screen, across the network." width="100%">
  </picture>
</p>

**Your screen and sound, live on another computer.** Straight over your own network, on Linux, Windows and macOS.

![KK Caster with three live streams](docs/screenshots/main.png)

## What it does

- **Sends a screen or window,** up to 4K and 120 pictures per second, with your graphics card doing the work.
- **Sends any sound:** a microphone, or what plays on your speakers.
- **Receives both.** Sound can arrive as a microphone that Discord, OBS and other programs can pick (Linux).
- **Shows what you send:** a small live picture on every stream, large with one click, and moving bars for sound.
- **Starts by itself:** streams you mark come back every time the app opens.
- **Stays out of the way** as an icon in the tray: hide the window there or with the button at the top, also on tiling desktops such as Hyprland.
- **No account, no server, no cloud.** Streams go from one computer to the other.

> Streams are not encrypted. Use KK Caster on a network you trust, or through a VPN.

![The live view](docs/screenshots/live-view.png)

## What is new in version 2

Version 1 was called Qt-Caster. This is a complete rebuild.

- **See your streams,** small, large or in a window of their own. The live view uses the picture that is being sent, not a second recording.
- **Also for Windows and macOS,** not only for Linux.
- **One small program.** No Qt, no helper processes, nothing left behind after a crash, and a stream that crashes it can't do so at every start.
- **Repairs itself:** a lost connection, a missing sound device or a port in use is explained in plain words and tried again.
- **Picks the best encoder itself:** NVIDIA, AMD, Intel, Apple, or the processor. You can still choose.
- **Never sends sound back:** the default microphone is skipped when KK Caster made it itself, and every card shows which device it records.
- **Late viewers get a picture** within two seconds, also when nothing moves on the screen.
- **Remembers your screen,** so that Linux doesn't ask again at every start.
- **Undo** when you remove a stream.
- **Light while hidden:** the live view costs nothing when nobody looks at it.
- **Five themes:** plain light, plain dark, Kompas light, Kompas dark and your own colours. Sharp on 4K.
- **Half the download:** 96 MB on Linux instead of 190.

![Kompas dark, dark, light and your own colours](docs/screenshots/themes.png)

## Start

1. Download the file for your system from the [releases](../../releases). There is nothing to install.
2. On the computer that sends: **Send a screen** or **Send sound**. Fill in the address of the other computer.
3. On the computer that receives: **Receive a screen** or **Receive sound**, with the same port.

Does the other computer not have KK Caster? Choose **How to receive this** in the menu of the stream for a ready-made command.

Used Qt-Caster before? Your pinned streams are taken over the first time. The old file stays where it is.

| System | Good to know |
|---|---|
| **Linux** | Needs PipeWire, and for screens a desktop portal (`xdg-desktop-portal` with the one for your desktop). Every current desktop has both. |
| **Windows** | Windows 10 or 11. Unpack the zip and start *KK Caster*. Allow it on your private network when Windows asks. |
| **macOS** | macOS 11 or newer. Allow screen recording and the microphone when macOS asks. The app isn't signed by Apple, so the first time you also choose *Open Anyway* in System Settings > Privacy & Security. |

**How far tested:** Linux the most. The Windows version is new, and the macOS version hasn't been on a real Mac yet. Please [tell us](../../issues) what doesn't work.

## Good to know

| Question | Answer |
|---|---|
| Nothing arrives | Is the port the same on both sides, and does the firewall of the receiver let that UDP port through? |
| The picture stutters over Wi-Fi | Lower **Data per second**, or use a cable. |
| No tray icon in GNOME | GNOME needs the *AppIndicator* extension. Without it, KK Caster stays open as a window. |
| Virtual microphone on Windows or macOS | Those systems only allow it through a driver, such as VB-CABLE or BlackHole. Play the received sound to that device. |
| Where are my settings? | Linux and macOS: `~/.config/kk-caster`. Windows: `%LOCALAPPDATA%\kk-caster`. The log is there too. |

## Try a connection

One command on each computer shows whether a stream arrives, and how well. No window, no settings, a made-up picture and tone.

```bash
kk-caster --test receive screen                      # first here
kk-caster --test send screen --to OTHER-COMPUTER     # then there
```

`kk-caster` is the file you downloaded. `sound` instead of `screen` tests sound. `--real` uses your real screen and microphone, and `--help` lists the rest. The result is JSON, and the exit code is 0 when it works.

## Build it

With Docker, for any system: `packaging/build.sh linux windows macos`. The result is in `dist/`.

Without Docker you need CMake 3.24, Ninja, GCC 13 or Clang 16, and GStreamer 1.28 or newer. All packages for Ubuntu 24.04 are in [ubuntu-packages.txt](packaging/ubuntu-packages.txt). Is the GStreamer of your system older? Then first run:

```bash
tools/build-libraries.sh build-libraries && export PKG_CONFIG_PATH=$PWD/build-libraries/lib/pkgconfig
```

```bash
cmake -B build -G Ninja && cmake --build build && ctest --test-dir build
```

**All tests:** `tools/coverage.sh` runs everything in a small desktop of its own, with sound, tray and screen sharing, and measures how much of our code the tests run. Below 85% it fails, also on every pull request. Not covered there: the parts only Windows or macOS can run.

| Folder | What is in it |
|---|---|
| `src/core` | streams, encoders, settings; no window needed |
| `src/platform` | screens, sound devices and tray, one file per system |
| `src/ui` | the window |
| `tests` | settings, real streams from sender to viewer, the window, and the whole program |
| `tools`, `packaging` | the downloads for each system |

## Credits

- [Khyretos](https://github.com/Khyretos) of [Kreative Kompas](https://kreative-kompas.com): Qt-Caster and this version, built together with AI (Claude and DeepSeek)
- [toboil-features](https://github.com/toboil-features): improved the README of Qt-Caster
- [GStreamer](https://gstreamer.freedesktop.org) and [PipeWire](https://pipewire.org), which do the heavy lifting, and [Qt](https://www.qt.io) and [linuxdeploy](https://github.com/linuxdeploy), on which version 1 was built

**Inside the program:** GStreamer, FFmpeg, x264, OpenH264, Opus, PipeWire, Dear ImGui, SDL, JSON for Modern C++, Inter, JetBrains Mono and Lucide. See [THIRD-PARTY.md](THIRD-PARTY.md) for the makers and licences.

## Licence

[GPL-3.0](LICENSE)

# Used in KK Caster

Built into the program, or next to it in the downloads. Thank you to everyone who made these.

| What | Used for | Licence |
|---|---|---|
| [GStreamer](https://gstreamer.freedesktop.org) and its plugins, the GStreamer team | recording, encoding, sending, receiving | LGPL-2.1+ |
| [GLib](https://gitlab.gnome.org/GNOME/glib), the GNOME project | under GStreamer | LGPL-2.1+ |
| [PipeWire](https://pipewire.org), Wim Taymans and others | screens, sound and virtual devices on Linux | MIT |
| [FFmpeg](https://ffmpeg.org), the FFmpeg developers | decoding, AAC | LGPL-2.1+, GPL-2.0+ parts in the Linux version |
| [x264](https://www.videolan.org/developers/x264.html), VideoLAN | encoding on the processor | GPL-2.0+ |
| [OpenH264](https://github.com/cisco/openh264), Cisco | encoding when nothing else works | BSD-2-Clause |
| [Opus](https://opus-codec.org), Xiph.Org | sound | BSD-3-Clause |
| [Dear ImGui](https://github.com/ocornut/imgui) 1.93.1, Omar Cornut | the window | MIT |
| [SDL](https://github.com/libsdl-org/SDL) 3.4.22, Sam Lantinga and others | window, graphics, tray icon on Windows and macOS | zlib |
| [JSON for Modern C++](https://github.com/nlohmann/json) 3.12.0, Niels Lohmann | settings | MIT |
| [Inter](https://github.com/rsms/inter), Rasmus Andersson | letters | [OFL 1.1](assets/fonts/Inter-OFL.txt) |
| [JetBrains Mono](https://github.com/JetBrains/JetBrainsMono), JetBrains | numbers | [OFL 1.1](assets/fonts/JetBrainsMono-OFL.txt) |
| [Lucide](https://github.com/lucide-icons/lucide) | icons | [ISC](assets/fonts/Lucide-LICENSE.txt) |

The downloads also hold the smaller libraries that these need. The Linux version has their licence texts in `usr/share/licenses`.

Only used to make the downloads: [type2-runtime](https://github.com/AppImage/type2-runtime) by the AppImage project (MIT, also the first part of the Linux file), [MinGW-w64](https://www.mingw-w64.org), [osxcross](https://github.com/tpoechtrager/osxcross) by Thomas Pöchtrager, [its Docker image](https://github.com/crazy-max/docker-osxcross) by CrazyMax, and [apple-codesign](https://github.com/indygreg/apple-platform-rs) by Gregory Szorc.

The Linux version has [GStreamer 1.28.10](https://github.com/GStreamer/gstreamer/releases/tag/1.28.10) and [PipeWire 1.6.12](https://github.com/PipeWire/pipewire/releases/tag/1.6.12), built by [build-libraries.sh](tools/build-libraries.sh). The source of its other libraries is in the [Ubuntu 24.04 archive](https://packages.ubuntu.com/noble/), of those in the Windows and macOS versions at [gstreamer.freedesktop.org](https://gstreamer.freedesktop.org/src/) and in [cerbero](https://gitlab.freedesktop.org/gstreamer/cerbero).

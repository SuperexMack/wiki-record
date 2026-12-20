# Wiki-Record

<p align="center">
  <img src="data/wiki-record.svg" alt="Wiki-Record Logo" width="120">
</p>

**Professional recording. Minimal resources. Native Linux experience.**

A small native screen recorder and screenshot tool: C++17, GTK3, GStreamer. No Electron, no Java, no browser engine.

## Features

- Full-screen recording, display selection (X11), custom region (drag, move, resize, live W×H)
- Explicit **Start / Pause / Resume / Stop**. Choosing a region or opening the screenshot selector never starts anything.
- MP4 or MKV (H.264, software x264 `ultrafast`), FPS 15/24/30/60, Low/Medium/High quality
- Audio: microphone, system audio, both mixed, or video-only; device selection; live mute buttons
- PNG screenshots of the full screen or a region, with explicit **Capture** / **Cancel**
- Recording timer, status indicator, recent recordings list, settings page
- Tray icon (when available), global shortcuts on X11

## Install (Ubuntu / Debian)

```bash
./install.sh            # system-wide into /usr/local (asks for sudo)
./install.sh --user     # into ~/.local, no root for the install step
./install.sh --no-deps  # skip the apt dependency step
```

The installer installs missing dependencies with `apt`, builds in a temporary folder, and only then replaces an older
Wiki-Record. If the build fails, the old version is left untouched. Your recordings and settings are never modified.

Uninstall:

```bash
./uninstall.sh                      # removes the app only
./uninstall.sh --remove-settings    # also deletes ~/.config/wiki-record
./uninstall.sh --remove-recordings  # also deletes the recordings folder (asks you to type "yes")
```
Add `--user` if you installed with `--user`.

Manual build: `cmake -S . -B build && cmake --build build -j$(nproc) && ./build/wiki-record`.

## Shortcuts

| Keys | Action |
|---|---|
| Ctrl+Alt+S | Screenshot (opens the area selector; press **Capture** or **Cancel**) |
| Ctrl+Alt+R | Open the recording controls |
| Ctrl+Alt+P | Pause / Resume |
| Ctrl+Alt+Q | Stop recording |

* **X11 sessions:** these work globally (even when the window is minimized).
* **Wayland sessions:** compositors do not allow apps to grab global keys, so they only work while the Wiki-Record window
  is focused. For global use, add custom keyboard shortcuts in your desktop settings that run these commands
  (they talk to the running instance):

```
wiki-record --screenshot-region   wiki-record --screenshot   wiki-record --show
wiki-record --start               wiki-record --pause-toggle wiki-record --stop     wiki-record --quit
```

## Wayland notes

Recording uses the XDG ScreenCast portal + PipeWire. The desktop shows its own "share screen" dialog, so the display is
chosen there. Screenshots use the Screenshot portal. Region selection works on top of the desktop. Wayland support has not
been tested on a real Wayland desktop (see BUILD_STATUS.md).

## Files

Recordings: `~/Videos/Wiki-Record` (changeable in Settings). Settings: `~/.config/wiki-record/config.ini`.

## Tips for older machines

Use 30 FPS (or 24), Low/Medium quality, and MKV if you want a recording that survives a crash. Recording the
Wiki-Record window itself is avoided by minimizing it when recording starts.

## Troubleshooting

* *No audio switches / disabled:* needs a PulseAudio or PipeWire-Pulse server and `pactl` (`sudo apt install pulseaudio-utils`).
* *"Missing GStreamer element":* `sudo apt install gstreamer1.0-plugins-{base,good,bad,ugly} gstreamer1.0-libav gstreamer1.0-pipewire`.
* *No tray icon on GNOME:* install the "AppIndicator and KStatusNotifierItem Support" extension. The app works without it.
* *Black recording on Wayland:* make sure `xdg-desktop-portal` and your desktop's portal backend (`-gnome`, `-kde`, `-gtk`) are installed.

## How Wiki-Record compares

| | **Wiki-Record** | GNOME built-in recorder (default) | OBS Studio | SimpleScreenRecorder |
|---|---|---|---|---|
| Focus | Small, simple recorder + screenshots | Quick, basic capture | Full streaming/production suite | Simple recorder |
| Toolkit | Native C++ / GTK3 | Part of GNOME Shell | Qt | Qt |
| Resource use | Light (software x264 `ultrafast`) | Light | Heavier | Light |
| Region selection | Yes (drag, move, resize, live size) | Yes | Yes (via scene setup) | Yes |
| Explicit Start / Pause / Resume / Stop | Yes | Start / Stop only | Yes | Yes |
| Microphone + system audio | Yes (mixed, per-source mute) | Limited, depends on version | Yes (advanced mixer) | Yes |
| Output formats | MP4, MKV | WebM | Many | Many |
| Screenshots (full / region) | Yes, with Capture / Cancel | Yes (separate tool) | No built-in screenshot tool | No |
| Wayland | Portal + PipeWire (untested on real hardware) | Yes | Yes | No (X11 only) |
| Scenes, overlays, streaming | No | No | Yes | No |
| Setup | `./install.sh` | Preinstalled | Package install | Package install |

Wiki-Record is not meant to replace OBS for streaming or heavy production work. It aims to be the lightweight
"just record my screen" tool for everyday use on older hardware.

> The comparison for other applications is based on general knowledge of their typical behaviour and can vary
> by version or distribution. Please verify before relying on it.

License: MIT.

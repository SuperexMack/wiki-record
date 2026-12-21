# Wiki-Record

<p align="center">
  <img src="data/wiki-record.svg" alt="Wiki-Record Logo" width="220">
</p>

<h1 align="center">Wiki-Record</h1>

<p align="center">
  <b>Professional recording. Minimal resources. Native Linux experience.</b><br>
  A small screen recorder and screenshot tool built with C++17, GTK3 and GStreamer.<br>
  No Electron, no Java, no browser engine.
</p>

<p align="center">
  <img src="https://img.shields.io/badge/platform-Linux-blue" alt="Platform: Linux">
  <img src="https://img.shields.io/badge/C%2B%2B-17-00599C" alt="C++17">
  <img src="https://img.shields.io/badge/GTK-3-4A86CF" alt="GTK 3">
  <img src="https://img.shields.io/badge/license-MIT-green" alt="License: MIT">
</p>

<p align="center">
  <a href="#features">Features</a> ·
  <a href="#camera-shape-gallery">Camera Shapes</a> ·
  <a href="#install-ubuntu--debian">Install</a> ·
  <a href="#shortcuts">Shortcuts</a> ·
  <a href="#troubleshooting">Troubleshooting</a>
</p>

---

## Features

### Recording

- Full-screen recording, display selection (X11) and custom region (drag, move, resize, live W×H)
- Explicit **Start / Pause / Resume / Stop**. Choosing a region never starts a recording.
- MP4 or MKV (H.264, software x264 `ultrafast`), 15/24/30/60 FPS, Low/Medium/High quality
- Optional mouse cursor, recording timer and status indicator

### Camera overlay

- Floating webcam window that is recorded along with your screen
- **8 shapes:** Rectangle, Circle, Oval, Rounded rectangle, Diamond, Hexagon, Star, Heart
- Drag to move, scroll to resize, right-click to close
- Position presets, size control and mirror mode
- Capped at 640×480 and 15 FPS to stay light

### Camera shape gallery

Choose from different camera overlay shapes to customize how your webcam appears in recordings.

<table>
  <tr>
    <td align="center">
      <img src="data/circle.png" width="150" alt="Circle camera shape"><br>
      <b>Circle</b>
    </td>
    <td align="center">
      <img src="data/heart.png" width="150" alt="Heart camera shape"><br>
      <b>Heart</b>
    </td>
    <td align="center">
      <img src="data/kite.png" width="150" alt="Kite camera shape"><br>
      <b>Kite</b>
    </td>
  </tr>
  <tr>
    <td align="center">
      <img src="data/rectangle-rounded.png" width="150" alt="Rounded rectangle camera shape"><br>
      <b>Rounded Rectangle</b>
    </td>
    <td align="center">
      <img src="data/star.png" width="150" alt="Star camera shape"><br>
      <b>Star</b>
    </td>
    <td align="center">
      <img src="data/shape-screeshot.png" width="150" alt="Camera shape selector"><br>
      <b>Shape Selector</b>
    </td>
  </tr>
</table>

### Smart zoom (X11)

- Zooms in on your clicks and follows the cursor
- Subtle (1.5×), Medium (2×) or Strong (2.5×)
- Applied after you stop recording, with an option to keep the original
- Skipped when the camera overlay is used

### Audio

- Microphone, system audio, both mixed, or video only
- Device selection and live mute buttons

### Screenshots and more

- PNG screenshots of the full screen or a region, with **Capture** / **Cancel**
- Recent recordings list and settings page
- Tray icon (when available), close to tray, global shortcuts on X11

## Install (Ubuntu / Debian)

```bash
./install.sh            # system-wide into /usr/local (asks for sudo)
./install.sh --user     # into ~/.local, no root for the install step
./install.sh --no-deps  # skip the apt dependency step
```

The installer installs missing dependencies with `apt`, builds in a temporary folder, and only then replaces an older Wiki-Record. If the build fails, the old version is left untouched. Your recordings and settings are never modified.

**Manual build:**

```bash
cmake -S . -B build && cmake --build build -j$(nproc) && ./build/wiki-record
```

**Uninstall:**

```bash
./uninstall.sh                      # removes the app only
./uninstall.sh --remove-settings    # also deletes ~/.config/wiki-record
./uninstall.sh --remove-recordings  # also deletes the recordings folder (asks you to type "yes")
```

Add `--user` if you installed with `--user`.

## Shortcuts

| Keys       | Action                               |
| ---------- | ------------------------------------ |
| Ctrl+Alt+S | Screenshot (opens the area selector) |
| Ctrl+Alt+R | Open the recording controls          |
| Ctrl+Alt+P | Pause / Resume                       |
| Ctrl+Alt+Q | Stop recording                       |

- **X11:** shortcuts work globally, even when the window is minimized.
- **Wayland:** they work only while the Wiki-Record window is focused. For global use, add custom shortcuts in your desktop settings that run these commands:

```bash
wiki-record --screenshot-region
wiki-record --screenshot
wiki-record --show
wiki-record --start
wiki-record --pause-toggle
wiki-record --stop
wiki-record --quit
```

## Wayland notes

Recording uses the XDG ScreenCast portal and PipeWire, so you choose the display in your desktop's "share screen" dialog. Screenshots use the Screenshot portal. Smart zoom is unavailable, and camera window positioning may not work. Wayland support has not been tested on a real Wayland desktop (see BUILD_STATUS.md).

## Files

| What            | Where                                           |
| --------------- | ----------------------------------------------- |
| Recordings      | `~/Videos/Wiki-Record` (changeable in Settings) |
| Settings        | `~/.config/wiki-record/config.ini`              |
| Camera settings | `~/.config/wiki-record/camera.ini`              |

**Tip for older machines:** use 24 or 30 FPS, Low/Medium quality, and MKV if you want a recording that survives a crash.

## Troubleshooting

- **Audio switches disabled:** you need PulseAudio or PipeWire-Pulse and `pactl` (`sudo apt install pulseaudio-utils`).
- **"Missing GStreamer element":** `sudo apt install gstreamer1.0-plugins-{base,good,bad,ugly} gstreamer1.0-libav gstreamer1.0-pipewire`
- **Camera does not start:** close other apps using the webcam, then click **Rescan cameras**.
- **Rough edges around the camera shape:** enable your desktop's compositor.
- **No tray icon on GNOME:** install the "AppIndicator and KStatusNotifierItem Support" extension.
- **Black recording on Wayland:** make sure `xdg-desktop-portal` and your desktop's portal backend are installed.

## How Wiki-Record compares

|                      | **Wiki-Record**              | GNOME built-in | OBS Studio             | SimpleScreenRecorder |
| -------------------- | ---------------------------- | -------------- | ---------------------- | -------------------- |
| Focus                | Small recorder + screenshots | Quick capture  | Streaming / production | Simple recorder      |
| Toolkit              | C++ / GTK3                   | GNOME Shell    | Qt                     | Qt                   |
| Resource use         | Light                        | Light          | Heavier                | Light                |
| Region selection     | Yes                          | Yes            | Via scene setup        | Yes                  |
| Pause / Resume       | Yes                          | No             | Yes                    | Yes                  |
| Mic + system audio   | Yes                          | Limited        | Yes                    | Yes                  |
| Webcam overlay       | Yes, 8 shapes                | No             | Yes                    | No                   |
| Output formats       | MP4, MKV                     | WebM           | Many                   | Many                 |
| Wayland              | Untested on real hardware    | Yes            | Yes                    | No                   |
| Streaming and scenes | No                           | No             | Yes                    | No                   |

> Details about other applications are based on general knowledge and can vary by version or distribution.

Wiki-Record is not meant to replace OBS. It aims to be the lightweight "just record my screen" tool for everyday use.

## Author

Made with ❤️ by **[Mohit Sati](https://x.com/mohitsatitwt)**.

## License

MIT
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
  <img src="https://img.shields.io/badge/license-Non--Commercial-red" alt="License: Non-Commercial">
</p>

<p align="center">
  <a href="#features">Features</a> ·
  <a href="#border-styles--padding">Border Styles</a> ·
  <a href="#camera-shape-gallery">Camera Shapes</a> ·
  <a href="#zoom-in--zoom-out-effects">Zoom Effects</a> ·
  <a href="#install-ubuntu--debian">Install</a> ·
  <a href="#contribution-guidelines">Contribution Guidelines</a> ·
  <a href="#shortcuts">Shortcuts</a> ·
  <a href="#troubleshooting">Troubleshooting</a> ·
  <a href="#support-the-project">Support</a>
</p>

---

> ### LICENSE WARNING DO NOT SELL THIS PROJECT
> **Wiki-Record is NOT free for commercial use.**
> You **cannot** sell, resell, sublicense, or make money from this project
> or any modified version of it without prior written permission from the
> author. If you do so **without asking permission, it is copyright
> infringement and legal action (case) will be taken against you.**
> Read the full terms in [`LICENSE`](LICENSE). Commercial permission
> contact: **Mohit Sati** — unilexerox@gmail.com / GitHub @SuperexMack.
>
> **You can use Wiki-Record freely for yourself — for streaming, tutorials,
> studies, work, or any personal purpose you like, for yourself or anyone.
> The only restriction is that you cannot sell this project (or any modified
> version of it) yourself.**

---

## Features

### Recording

- Full-screen recording, display selection (X11) and custom region (drag, move, resize, live W×H).
- Explicit **Start / Pause / Resume / Stop**. Choosing a region never starts a recording.
- MP4 or MKV (H.264, software x264 `ultrafast`), 15/24/30/60 FPS, Low/Medium/High quality.
- Optional mouse cursor, recording timer and status indicator.
- **Live privacy blur while recording** (X11 and Wayland): on the **Record** tab, turn on **PRIVACY BLUR (LIVE DURING RECORDING)** and add one or more exact **W×H** areas with the full-screen drag selector. Every selected area stays blurred for the entire recording, in place on every frame; use **Remove** / **Clear all** to edit the list. Switch it **off** to record with no blur at all. The selected areas (and switch state) are saved in your config for next time.
- **Laser pointer trail while recording** (X11 and Wayland): in **Settings → LASER POINTER**, turn on the laser trail. Recording starts in **Laser mode**, where left-button drags draw a glowing pointer stroke on the live screen and in the recorded video, without clicking, selecting text, following links or dragging items in the app underneath. A floating control bar appears at the top of the screen with **Pause laser** / **Resume laser** and **Erase all** buttons; drag its grip to move it anywhere on the monitor. Choose how many **seconds** each trail stays after release, or turn on **permanent** to keep trails until the recording ends, and set the trail **thickness** in pixels. Press **Esc** (or right-click) to leave Laser mode and use apps normally; press **Ctrl+Alt+L** on X11, or run `wiki-record --laser-toggle` from a desktop shortcut on Wayland, to enter Laser mode again. Switch the feature **off** to record normally.

### Video Blur

- Open the **Blur** tab and choose any recorded video — or click **Blur** next to a recording in the **Recent** tab to jump straight in. The original file is never changed.
- The editor is split into clear steps: **1 Choose video → 2 Check & mark → 3 Blur times & boxes → 4 Save**.
- **Live blur preview:** the preview shows the actual blur effect on the video exactly as it will be saved, with a matching outline and a **Blur ON at this moment** indicator. Scrub with the slider or the timeline; saved blur ranges appear as colored bars: green (ready), amber (box missing) or red (check time).
- **Pick timing directly on the timeline:** drag the two large circles under the video — **S** (start) and **E** (end). A colored line joins them so the selected range is obvious, and the times are shown right below. Click **Put** to save that range; the circles disappear and the new blur time is ready for a box. Use **+ Add another blur time** for the next range (the button becomes **Cancel new time** while picking).
- **Drag the blur box for that time:** with the time selected, drag a box directly on the video preview to choose exactly which area to hide. You can drag the box **before or after** clicking **Put** — it is saved with that blur time and blurred only during that time's **Start → End** range, not for the whole video. Each blur time keeps its own box, so you can reuse different moments or areas. Use **Clear box** / **Remove** to edit it.
- **Edit any saved time again:** click a saved time in the list, its colored bar on the timeline, or **Edit time** to bring back its S / E circles. Drag them and click **Put** to apply the change; drag a new box on the preview to change that time's area. Each row shows a clear badge: **✓ Blur box … px — ready**, **⚠ No blur box — drag one on the preview**, or **⚠ Check start / end time**.
- For rare millisecond / microsecond fine-tuning, open **Exact start / end time (optional — for ms / µs fine-tuning)** and type seconds (`3.5`) or `H:MM:SS.mmm`; invalid values are highlighted and **Save** waits until you click **Put** to apply changed circles.
- Click **▶ Play preview** / **⏸ Pause preview** to watch with the blur applied; the preview pauses when saving starts.
- Click **Save blurred copy** — progress is shown, and the **Blur Saved Successfully** dialog lists how many frames each blur range actually blurred. If any range blurred **0 frames**, a warning dialog highlights it so nothing is silently missed. Use **▶ Play video** or **Open folder** right from the dialog. The blurred copy is saved next to the original (e.g. `video-blurred.mp4` or `video-blurred.mkv`).
- Post-processing is software-based (GTK3 + GStreamer), so it works on both X11 and Wayland.

### Border Styles & Padding

Make your recordings look polished without opening a video editor.

- Choose from a collection of cool border designs.
- Add padding around your screen so the content has room to breathe.
- Get a clean, presentation-ready look for tutorials, demos and social posts.

<p align="center">
  <a href="data/design.png"><img src="data/design.png" width="100%" alt="Wiki-Record border styles and padding selection"></a>
</p>

<p align="center"><b>Click the image to view it in full size.</b></p>

### Camera overlay

- Floating webcam window that is recorded along with your screen.
- **8 shapes:** Rectangle, Circle, Oval, Rounded rectangle, Diamond, Hexagon, Star, Heart.
- Drag to move, scroll to resize, right-click to close.
- Position presets, size control and mirror mode.
- Capped at 640×480 and 15 FPS to stay light.

### Camera shape gallery

Customize your webcam appearance with different camera overlay shapes.

<p align="center">
  <a href="data/circle.png"><img src="data/circle.png" width="150" alt="Circle camera shape"></a>
  <a href="data/heart.png"><img src="data/heart.png" width="150" alt="Heart camera shape"></a>
  <a href="data/kite.png"><img src="data/kite.png" width="150" alt="Kite camera shape"></a>
</p>

<p align="center">
  <a href="data/rectangle-rounded.png"><img src="data/rectangle-rounded.png" width="150" alt="Rounded rectangle camera shape"></a>
  <a href="data/star.png"><img src="data/star.png" width="150" alt="Star camera shape"></a>
  <a href="data/shape-screeshot.png"><img src="data/shape-screeshot.png" width="150" alt="Camera shape selector"></a>
</p>

<h2 align="center">CLICK ON ANY IMAGE TO VIEW IT IN FULL SIZE!</h2>

<p align="center"><b>Click the shapes above to see the images clearly.</b></p>

### Zoom In & Zoom Out Effects

- Add zoom-in and zoom-out effects directly to your recordings.
- Create engaging zoom effects without relying on external video editing applications.
- Built-in zoom effects make it easier to highlight important areas of your screen.
- Keep your recording workflow lightweight and simple.

### Smart Zoom

- Automatically zooms in on mouse clicks and follows the cursor.
- Choose between Subtle (1.5×), Medium (2×) or Strong (2.5×) zoom levels.
- Applied after you stop recording, with an option to keep the original.
- Skipped when the camera overlay is used.
- On Wayland, Smart Zoom needs read access to pointer event devices (`/dev/input/event*`) and a desktop portal that supports cursor metadata. While active, the cursor is drawn as a standard arrow.

### Laser pointer

- Turn on **Settings → LASER POINTER** and start recording: **Laser mode** is active from the start. A crosshair appears and you can draw on any website or app while left-dragging; the underlying page never receives the click, so text, images and links are not selected or dragged.
- Press **Esc** (or right-click) to hand the mouse and keyboard back to your apps. On X11 press **Ctrl+Alt+L** to re-enter Laser mode at any time; on Wayland bind `wiki-record --laser-toggle` in your desktop's custom shortcuts (or use the tray menu while Laser mode is off).
- Each stroke can fade after the configured **seconds** or stay **permanent** until the recording ends, with adjustable **thickness**. Trails are shown live on the physical screen and captured into the recording, so both stay in sync; the timed fade applies to both as well. If the live overlay is unavailable, the strokes are burned into the recorded frames instead.
- While recording, a floating bar at the top of the screen has **Pause laser** / **Resume laser** and **Erase all** buttons. Pause stops new strokes and returns normal mouse input to apps while keeping existing trails; click Resume to draw again. **Erase all** immediately clears every stroke from the live screen and from future recorded frames. Drag the bar by its grip or background to move it anywhere on the monitor; its buttons remain clickable and the bar itself never leaves laser marks.
- On X11, Laser mode uses an X11 pointer and keyboard grab with a crosshair cursor, and the control bar is a small override-redirect window so it never hides the desktop. On Wayland it uses a transparent full-screen input overlay plus transparent full-monitor controls, with input restricted to the control bar so clicks elsewhere reach the apps underneath; this depends on your compositor supporting transparent always-on-top windows. If you get stuck in Laser mode on Wayland, right-click exits, or run `wiki-record --laser-toggle` from another terminal/desktop shortcut.

### Audio

- Microphone, system audio, both mixed, or video only.
- Optional mouse click sound effect mixed into recordings, with an on/off toggle in Settings.
- **Click Pop Sound:** Adds a subtle pop sound whenever you click during a recording, making tutorials, walkthroughs and screen demonstrations more interactive.
- Enable or disable click sounds anytime from Settings, depending on your preference.
- On Wayland, click sound needs read access to mouse event devices (`/dev/input/event*`); use the **Grant input access…** button in Settings, which installs a udev rule for pointer devices. The same access also enables Smart Zoom on Wayland. Use **Remove input access…** in the same card to uninstall the rule and revoke the access again. See Wayland notes below.
- Device selection and live mute buttons.

### Screenshots and more

- PNG screenshots of the full screen or a region, with **Capture** / **Cancel**.
- Recent recordings list and settings page.
- Tray icon (when available), close to tray, global shortcuts on X11.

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

## Contribution Guidelines

Contributions are welcome! For project setup, build, install, uninstall, and detailed contribution instructions, read [`CONTRIBUTING.md`](CONTRIBUTING.md). To keep the project consistent and collaboration smooth, please also follow these guidelines:

1. Always read [`CONTRIBUTING.md`](CONTRIBUTING.md) before contributing.
2. Check existing issues before opening a new one.
3. Discuss major changes with the maintainers before implementation.
4. Wait for a maintainer to review an issue and explicitly give you the go-ahead before starting work on it.
5. Keep each pull request focused on one specific change.
6. Follow the project's coding conventions.
7. Write clear and meaningful commit messages.
8. Test your changes before submitting a pull request.
9. Do not break existing functionality.
10. Write a clear pull request description explaining what changed, why it was changed, and how it was implemented.
11. Do not include unrelated changes in a pull request.
12. Be respectful toward maintainers and contributors.
13. Do not spam maintainers with requests for reviews or merges.
14. Address review comments properly.
15. Do not push directly to `main` or `master` without permission.
16. Do not self-merge pull requests without permission.
17. Avoid introducing unnecessary dependencies.
18. Respect the project's license and Code of Conduct.
19. Give proper credit to other contributors.
20. Keep your fork and feature branch up to date.
21. Resolve merge conflicts before requesting a review.
22. Do not create duplicate pull requests for the same issue.
23. Do not force-push or rewrite shared branch history without a valid reason or permission.
24. Respect the maintainers' final decisions.
25. Prioritize quality over quantity. Focus on meaningful contributions rather than increasing your contribution count.

## Shortcuts

| Keys | Action |
|---|---|
| Ctrl+Alt+S | Screenshot (opens the area selector) |
| Ctrl+Alt+R | Open the recording controls |
| Ctrl+Alt+P | Pause / Resume |
| Ctrl+Alt+Q | Stop recording |
| Ctrl+Alt+L | Toggle Laser mode while recording (X11) |

- **X11:** shortcuts work globally, even when the window is minimized.
- **Wayland:** they work only while the Wiki-Record window is focused. For global use, add custom shortcuts in your desktop settings that run these commands:

```bash
wiki-record --screenshot-region
wiki-record --screenshot
wiki-record --show
wiki-record --start
wiki-record --pause-toggle
wiki-record --stop
wiki-record --laser-toggle
wiki-record --quit
```

## Wayland notes

Recording uses the XDG ScreenCast portal and PipeWire, so you choose the display in your desktop's "share screen" dialog. Screenshots use the Screenshot portal. Camera window positioning may not work.

**Wayland verification (this release):** tested end-to-end on GNOME Wayland/Mutter 46 — portal ScreenCast recording through the real share picker, pause/resume with paused time excluded from the file, clean stop/EOS finalization, and steady 30/60 FPS frame timing with no lag in the recorded output; X11 recording was re-verified right after with no regression. On GNOME the portal requests pass the main window's identifier (`x11:<xid>` / `wayland:<surface>`), which the portal backend requires to associate its dialog with Wiki-Record — without it, screenshots and the share picker fail on GNOME.

Click sound and Smart Zoom work on Wayland when Wiki-Record can read mouse button events from `/dev/input/event*` and the portal supports cursor metadata (Smart Zoom is skipped otherwise; recording and click sound still work). Use **Settings → Click sound → Grant input access…** to install a udev rule (`/etc/udev/rules.d/70-wiki-record-input.rules`) that grants only the active desktop user read access to mouse/touchpad event devices; it asks for administrator authentication and does not grant keyboard access. **Remove input access…** in the same card deletes the rule and revokes the access again. Alternatively, add your user to the `input` group (log out and back in) — note that group can also read keyboard devices. Touchpad tap-to-click may not trigger click sound, and sandboxed installs (Flatpak/Snap) cannot read `/dev/input`. While Smart Zoom is active on Wayland, the cursor is drawn as a standard arrow instead of the desktop's cursor shape. Wayland behavior depends on the desktop portal backend and compositor (see BUILD_STATUS.md).

## Files

| What | Where |
|---|---|
| Recordings | `~/Videos/Wiki-Record` (changeable in Settings) |
| Settings | `~/.config/wiki-record/config.ini` |
| Camera settings | `~/.config/wiki-record/camera.ini` |

**Tip for older machines:** use 24 or 30 FPS, Low/Medium quality, and MKV if you want a recording that survives a crash.

## Troubleshooting

- **Audio switches disabled:** you need PulseAudio or PipeWire-Pulse and `pactl` (`sudo apt install pulseaudio-utils`).
- **Click sound or Smart Zoom disabled on Wayland:** use **Settings → Click sound → Grant input access…** and approve the administrator prompt. To revoke it later, use **Remove input access…** in the same card. If the UI is unavailable, grant read access to `/dev/input/event*`, for example `sudo usermod -aG input "$USER"` followed by a log out and back in. Touchpad tap-to-click may not be detected because it is synthesized by the compositor.
- **Smart Zoom does nothing on Wayland:** make sure **Zoom on click** is enabled and pointer input access is granted. Smart Zoom also requires the desktop portal to advertise cursor metadata; if it is unsupported, recording still works and Smart Zoom is skipped. It is also skipped when the camera overlay is used.
- **"Missing GStreamer element":** `sudo apt install gstreamer1.0-plugins-{base,good,bad,ugly} gstreamer1.0-libav gstreamer1.0-pipewire`
- **Camera does not start:** close other apps using the webcam, then click **Rescan cameras**.
- **Rough edges around the camera shape:** enable your desktop's compositor.
- **No tray icon on GNOME:** install the "AppIndicator and KStatusNotifierItem Support" extension.
- **Black recording on Wayland:** make sure `xdg-desktop-portal` and your desktop's portal backend are installed.
- **Recording frozen/stuttering on GNOME 50 (mutter 50.1):** mutter 50.1 stops delivering frames to shared-memory (SHM) screencast streams while a fullscreen window uses direct scanout. Wiki-Record now negotiates DMABuf streams first on Wayland (falling back to system memory only if the backend cannot deliver DMABuf), which avoids the freeze. If *every* portal dialog (file chooser, screenshot, sharing) suddenly hangs after a monitor change, the portal daemon itself can deadlock on Ubuntu 26.04's portal build — restart it with `systemctl --user restart xdg-desktop-portal`.

## How Wiki-Record compares

| Feature | **Wiki-Record** | GNOME built-in | OBS Studio | SimpleScreenRecorder |
|---|---|---|---|---|
| Focus | Small recorder + screenshots | Quick capture | Streaming / production | Simple recorder |
| Toolkit | C++ / GTK3 | GNOME Shell | Qt | Qt |
| Resource use | Light | Light | Heavier | Light |
| Region selection | Yes | Yes | Via scene setup | Yes |
| Video blur editor (live blur preview, timeline, playhead timings, ms/µs time fields, Play/Pause preview) | Yes, unlimited, X11 + Wayland | No | Via scene setup | No |
| Live blur while recording (on/off switch, multiple exact areas) | Yes, X11 + Wayland | No | Via scene setup | No |
| Laser pointer trail while recording (selection-free Laser mode, live screen + video, on/off, seconds or permanent, thickness, draggable Pause/Resume laser + Erase all bar) | Yes, X11 + Wayland | No | Via plugins/setup | No |
| Pause / Resume | Yes | No | Yes | Yes |
| Mic + system audio | Yes | Limited | Yes | Yes |
| Webcam overlay | Yes, 8 shapes | No | Yes | No |
| Border styles + padding | Yes, built-in | No | Via scene setup | No |
| Zoom In / Zoom Out Effects | Yes, built-in | No | Via scene/transformation setup | No |
| Automatic Smart Zoom | Yes (X11; Wayland with pointer access) | No | Via plugins/setup | No |
| Mouse click sound effects | Yes, toggle in Settings (Wayland needs `/dev/input` access) | No | Via plugins/setup | No |
| Output formats | MP4, MKV | WebM | Many | Many |
| Wayland | Yes — tested on GNOME/Mutter (portal picker recording, pause/resume, live blur/laser paths verified end-to-end) | Yes | Yes | No |
| Streaming and scenes | No | No | Yes | No |

> Details about other applications are based on general knowledge and can vary by version or distribution.

Wiki-Record is meant to replace OBS. It aims to be the lightweight "just record my screen" tool for everyday use.

## Support the Project

Wiki-Record is built and maintained in my free time. If it helps your workflow, tutorials, or studies — and you'd like to see it keep improving — you can support its development through either platform below. Every contribution is genuinely appreciated.

<p align="center">
  <a href="https://buymeacoffee.com/mohitsati">
    <img src="https://img.shields.io/badge/Buy%20Me%20a%20Coffee-support%20the%20project-FFDD00?style=for-the-badge&logo=buy-me-a-coffee&logoColor=black" alt="Buy Me a Coffee">
  </a>
  &nbsp;
  <a href="https://github.com/sponsors/SuperexMack">
    <img src="https://img.shields.io/badge/GitHub%20Sponsors-sponsor%20development-EA4AAA?style=for-the-badge&logo=githubsponsors&logoColor=white" alt="GitHub Sponsors">
  </a>
</p>

## Author

Made with ❤️ by **[Mohit Sati](https://x.com/mohitsatitwt)**.

## License

**Non-Commercial License All Rights Reserved.** Copyright (c) 2026 Mohit Sati (SuperexMack).

**YOU CANNOT SELL THIS PROJECT.** Commercial use, selling, reselling, sublicensing, or any kind of monetization (paid products, paid support, paid hosting, paid versions, etc.) is strictly prohibited without prior written permission from the author. If anyone does this **without asking permission**, it is copyright infringement and **legal action (case) will be taken** against them.

Free to use only for personal, educational, and non-commercial purposes. See [`LICENSE`](LICENSE) for the full terms. For commercial permission, contact **Mohit Sati** unilexerox@gmail.com / GitHub @SuperexMack.

**You can use Wiki-Record freely for yourself — for streaming, tutorials, studies, work, or any personal purpose you like, for yourself or anyone. The only restriction is that you cannot sell this project (or any modified version of it) yourself.**
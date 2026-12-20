# BUILD_STATUS

Version 0.1.0. Test environment: Ubuntu 24.04 container, Xvfb (X11), PulseAudio with virtual devices, 1 CPU core,
no GPU, no Wayland. "Tested" below means verified there. Nothing here has run on real hardware yet.

## Phase 1 — Working foundation: DONE
| Item | Status |
|---|---|
| GTK3 app, dark UI, Record / Recent / Settings pages | Built; rendered and visually checked |
| Full-screen recording (X11, `ximagesrc` + x264) | Tested: valid H.264 MP4, correct size, decodes |
| Start / Pause / Resume / Stop | Tested: paused time is excluded from the file |
| Timer, status indicator, recent list, FPS / quality / format settings | Built; UI checked, settings persisted to config.ini |

## Phase 2 — Essential features: DONE (X11), Wayland untested
| Item | Status |
|---|---|
| Screenshot full screen / region (PNG) | Tested: 1280×720 and 400×250 files |
| Region selector: drag, move, resize, live W×H, Capture/Cancel, Esc | Tested with synthetic mouse input; never captures on its own |
| Region recording | Tested through the real UI: 400×250 MP4; selecting a region started nothing |
| Microphone + system audio, mixed | Tested with virtual PulseAudio devices: MKV with H.264 + AAC, non-silent audio |
| Mute buttons, video-only mode, MP4 + audio | Implemented, **not tested** |
| Display selection with several monitors, HiDPI | Implemented, **not tested** (single display only) |
| Wayland: ScreenCast + Screenshot portals, PipeWire | Implemented, compiled, **not tested** (no Wayland session available) |

## Phase 3 — Packaging and integration: DONE
| Item | Status |
|---|---|
| install.sh: dependency install, existing-install detection, safe replace | Tested: fresh `--user` install, reinstall over existing, system install to /usr/local |
| Failed build leaves the old version untouched | Tested |
| uninstall.sh keeps recordings and settings by default; `--remove-settings` | Tested |
| `--remove-recordings` (typed confirmation) | Implemented, **not tested** |
| Desktop entry + SVG icon | Installed to the right folders; **not verified in a real desktop shell** |
| Global shortcuts Ctrl+Alt+S / P / Q (X11) | Tested with synthetic key events; Ctrl+Alt+R implemented but not exercised |
| Tray icon (AppIndicator) | Compiled in; **not verified** (no tray host in the test display) |
| Wayland global shortcuts | Not possible; use the `--screenshot-region` / `--pause-toggle` / `--stop` / `--show` commands |

## Measured resource use (sandbox, software encoding)
* Idle: about 89 MB RSS.
* Recording 1280×720 @ 30 FPS, Medium quality: about 14% of one core, about 110 MB RSS.
* Not measured on the target i3 (11th gen) / 8 GB machine; expect similar or better with 4 cores.

## Known gaps
* Software x264 only; no VA-API hardware encoding yet.
* Debian was not tested (Ubuntu 24.04 only); package names are the same on current Debian.
* Window selection and webcam are out of scope for the MVP.

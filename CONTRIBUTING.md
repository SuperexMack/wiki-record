# Contributing to Wiki-Record

Thank you for your interest in contributing to Wiki-Record! This document explains how to set up the project, build and install it, uninstall it, and follow the contribution rules.

Wiki-Record is a lightweight C++17 screen recorder and screenshot tool built with GTK3 and GStreamer for Linux. Contributions of all sizes are welcome, whether they fix bugs, improve the user interface, add features, improve documentation, or help with testing.

By contributing, you agree to follow the guidelines in this document and respect the project's Non-Commercial license (selling this project is strictly prohibited, and violation will lead to legal action).

---

## Table of Contents

- [Project Setup](#project-setup)
  - [Prerequisites](#prerequisites)
  - [Clone the Repository](#clone-the-repository)
- [Install with `install.sh`](#install-with-installsh)
  - [Install Options](#install-options)
  - [What the Installer Does](#what-the-installer-does)
- [Manual Build for Development](#manual-build-for-development)
  - [Install Dependencies Manually](#install-dependencies-manually)
  - [Build the Project](#build-the-project)
  - [Run Wiki-Record](#run-wiki-record)
  - [Manual CMake Install](#manual-cmake-install)
- [Uninstall with `uninstall.sh`](#uninstall-with-uninstallsh)
- [Project Structure](#project-structure)
- [Testing Your Changes](#testing-your-changes)
- [Contribution Rules](#contribution-rules)
- [Contribution Workflow](#contribution-workflow)
- [Pull Request Description Template](#pull-request-description-template)
- [License](#license)

---

## Project Setup

### Prerequisites

Wiki-Record targets Ubuntu, Debian, and their derivatives.

You need:

- Linux with X11 or a supported Wayland desktop
- A C++17 compiler (`g++`)
- CMake 3.16 or newer
- `pkg-config`
- GTK 3 development files
- GStreamer 1.0 development files and plugins
- `libx11-dev` for X11 global shortcuts and region handling (optional in CMake, but recommended)
- `libayatana-appindicator3-dev` for the tray icon (optional in CMake)
- PulseAudio utilities and an audio server (PulseAudio or PipeWire-Pulse) for audio recording
- `xdg-desktop-portal` for Wayland recording and screenshots

The helper script `install.sh` can install missing packages automatically on Ubuntu/Debian.

### Clone the Repository

Fork the repository on GitHub, then clone your fork:

```bash
git clone https://github.com/<your-username>/wiki-record.git
cd wiki-record
```

Add the original repository as an upstream remote so you can keep your fork up to date:

```bash
git remote add upstream https://github.com/SuperexMack/wiki-record.git
git fetch upstream
```

Create a branch for your work before making changes:

```bash
git checkout -b fix/short-description
```

Use a clear branch name that describes the change, such as `fix/region-selector-crash` or `feature/click-sound-volume`.

---

## Install with `install.sh`

`install.sh` is the recommended way to install Wiki-Record. It installs missing dependencies, builds the project in a temporary directory, and safely replaces any existing installation.

Make sure you run it from the repository directory:

```bash
./install.sh
```

By default, this installs Wiki-Record system-wide into `/usr/local` and uses `sudo` when required.

### Install Options

```bash
./install.sh                  # System-wide install to /usr/local
./install.sh --user           # Per-user install to ~/.local
./install.sh --no-deps        # Skip the apt dependency installation step
./install.sh --user --no-deps # Combine options as needed
./install.sh --help           # Show available options
```

You can also override the install location with the `PREFIX` environment variable:

```bash
PREFIX=/custom/path ./install.sh
```

For `--user`, the default prefix is `$HOME/.local`. No root access is needed for the install step itself, but the script may still use `sudo` to install missing apt dependencies unless `--no-deps` is used or the dependencies are already installed.

### What the Installer Does

1. Checks that the system is Ubuntu/Debian based. On other distributions, it warns you and skips apt dependency installation.
2. Detects existing Wiki-Record installations in `/usr/local`, `/usr`, or `~/.local`.
3. Installs missing dependencies with `apt-get` unless `--no-deps` is passed.
4. Verifies that required build tools and development packages are available.
5. Builds the project in a temporary directory with CMake in `Release` mode.
6. Keeps the existing installation untouched if configuration or compilation fails.
7. Backs up and safely replaces an existing installation, restoring the previous version if installation fails.
8. Writes an install manifest to:

```text
$PREFIX/share/wiki-record/install_manifest.txt
```

9. Updates the desktop database and icon cache when those tools are available.
10. Leaves your recordings and settings untouched.

After installing, launch Wiki-Record from the application menu or run:

```bash
wiki-record
```

If `PREFIX/bin` is not on your `PATH`, add it to your shell configuration so you can run `wiki-record` from a terminal.

---

## Manual Build for Development

Use a manual CMake build while developing so you can quickly rebuild and test changes. Use `install.sh` when you want to test the complete installation and replacement flow.

### Install Dependencies Manually

On Ubuntu/Debian:

```bash
sudo apt-get update
sudo apt-get install -y \
  build-essential cmake pkg-config \
  libgtk-3-dev libgstreamer1.0-dev libgstreamer-plugins-base1.0-dev \
  libx11-dev libayatana-appindicator3-dev \
  gstreamer1.0-tools gstreamer1.0-plugins-base gstreamer1.0-plugins-good \
  gstreamer1.0-plugins-bad gstreamer1.0-plugins-ugly gstreamer1.0-libav \
  gstreamer1.0-x gstreamer1.0-pulseaudio gstreamer1.0-pipewire \
  pulseaudio-utils xdg-desktop-portal
```

Notes:

- If `libx11-dev` is missing, CMake warns that X11 support and global shortcuts are disabled.
- If `libayatana-appindicator3-dev` is missing, CMake warns that the tray icon is disabled.
- Audio features require PulseAudio or PipeWire-Pulse and `pactl`.
- Wayland recording and screenshots require `xdg-desktop-portal` and a working desktop portal backend.

### Build the Project

From the repository root:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
```

For debugging, you can use `Debug` instead:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j"$(nproc)"
```

The build directory is ignored by Git, so generated files will not be committed.

### Run Wiki-Record

Run the binary directly from the build directory:

```bash
./build/wiki-record
```

### Manual CMake Install

If you prefer to install the build manually:

```bash
sudo cmake --install build --prefix /usr/local
```

Or for a per-user install:

```bash
cmake --install build --prefix "$HOME/.local"
```

Manual installation does not create the install manifest used by `uninstall.sh`. For normal installation and safe upgrades, use `install.sh` instead.

---

## Uninstall with `uninstall.sh`

`uninstall.sh` removes the application files listed in the install manifest. By default, it keeps your recordings and settings.

Match the uninstall mode to the way you installed Wiki-Record:

```bash
./uninstall.sh                       # Remove system-wide install from /usr/local
./uninstall.sh --user                # Remove per-user install from ~/.local
./uninstall.sh --remove-settings     # Also delete ~/.config/wiki-record
./uninstall.sh --remove-recordings   # Also delete recordings (asks for typed confirmation)

# Combine options as needed:
./uninstall.sh --user --remove-settings --remove-recordings
```

You can use `PREFIX` if you installed to a custom location:

```bash
PREFIX=/custom/path ./uninstall.sh
```

### What the Uninstaller Does

1. Attempts to stop a running Wiki-Record instance using `wiki-record --quit`.
2. Reads `$PREFIX/share/wiki-record/install_manifest.txt` and removes the listed application files.
3. Cleans up empty Wiki-Record data directories and updates desktop/icon caches when possible.
4. With `--remove-settings`, deletes the configuration directory:
   - `$XDG_CONFIG_HOME/wiki-record`, or
   - `~/.config/wiki-record` when `XDG_CONFIG_HOME` is not set.
5. With `--remove-recordings`, finds the recordings directory from `config.ini`. If it is not configured, it falls back to the XDG Videos directory (`xdg-user-dir VIDEOS`, usually `~/Videos`), or `$HOME` if that command is unavailable, and uses the `Wiki-Record` subdirectory. It asks you to type `yes` before deleting anything.
6. Keeps recordings and settings unless the corresponding removal option is passed.

---

## Project Structure

```text
wiki-record/
├── CMakeLists.txt        # Build configuration and installation rules
├── CONTRIBUTING.md       # This guide
├── LICENSE               # Non-Commercial license (selling prohibited)
├── README.md             # User-facing documentation
├── BUILD_STATUS.md       # Current build/test status and known gaps
├── install.sh            # Dependency, build, and install helper
├── uninstall.sh          # Safe uninstall helper
├── data/                 # Desktop entry, icon, screenshots, and sound assets
└── src/                  # C++17 source files and headers
```

Important implementation areas include:

- `src/main.cpp` and `src/main_window.cpp` — application startup and GTK UI
- `src/recorder.cpp` — screen recording pipeline
- `src/audio.cpp` and `src/click_sound.cpp` — audio capture and click sound mixing
- `src/screenshot.cpp`, `src/region_selector.cpp` — screenshot and region selection
- `src/camera.cpp`, `src/border.cpp`, `src/zoom_*.cpp` — camera overlay, borders, and zoom effects
- `src/portal.cpp` — Wayland desktop portal integration
- `src/shortcuts.cpp` and `src/tray.cpp` — shortcuts and tray integration
- `src/config.cpp` — settings persistence

Read the surrounding code before changing it and follow the existing style.

---

## Testing Your Changes

The repository does not currently include an automated test suite. Contributors are expected to test their changes manually before submitting a pull request.

At minimum:

1. Confirm the project builds without errors:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
```

2. Check that your change does not introduce new compiler warnings.
3. Test the feature or bug fix you changed and any related workflows.
4. Verify that existing functionality still works.

Useful areas to check when relevant:

- Starting, pausing, resuming, and stopping a recording
- MP4 and MKV output, FPS, and quality settings
- Microphone, system audio, mute controls, and click sounds
- Full-screen, display, and region recording
- Full-screen and region screenshots
- Camera overlay shapes and positioning
- Border styles, padding, zoom effects, and Smart Zoom
- Shortcuts, tray icon, settings persistence, and recent recordings
- `install.sh` and `uninstall.sh` behavior if you modify scripts, CMake, or dependencies
- Recovery behavior when replacing an existing installation

X11 is the primary tested environment. Wayland support exists in the code but may be untested on real Wayland hardware. Be honest in your pull request about what you tested and what remains untested.

Do not commit build artifacts, generated files, recordings, or local configuration. The `.gitignore` file already excludes common build and runtime files.

---

## Contribution Rules

These rules exist to keep the project consistent, maintainable, and welcoming. Please follow all of them.

### 1. Always read `CONTRIBUTING.md` before contributing

Read this entire document before starting work so you understand the setup steps, build commands, testing expectations, and contribution process. Check for updates to this file when you return to the project after some time.

### 2. Check existing issues before creating a new one

Search open and closed issues, pull requests, and the documentation before opening a new issue. If an existing issue already describes the problem, add a helpful comment with additional details instead of creating a duplicate.

When opening a new issue, include a clear title, steps to reproduce, expected behavior, actual behavior, your environment (distribution, desktop, X11/Wayland), Wiki-Record version, relevant logs, and screenshots or recordings if the issue is visual.

### 3. Discuss major changes with maintainers before implementation

Open an issue or discussion before starting large features, architectural changes, UI redesigns, new dependencies, build-system changes, or behavior changes. This avoids wasted work and ensures the proposed direction fits the project's scope.

### 4. Wait for a maintainer to review the issue and explicitly give you the go-ahead

Do not start implementing an issue until a maintainer has reviewed it and explicitly approved you to work on it. Comment on the issue to explain your intended approach, then wait for confirmation. Do not assume an issue is assigned to you just because you commented on it.

### 5. Keep each pull request focused on one specific change

One pull request should solve one problem or implement one feature. Avoid mixing bug fixes, refactoring, formatting changes, documentation updates, and unrelated cleanup in the same pull request. Split large work into smaller, reviewable pull requests when appropriate.

### 6. Follow the project's coding conventions

Use C++17, GTK3, GLib/GStreamer APIs, and the existing project style. Match the formatting, naming, namespace usage, header guards/pragmas, comments, and error handling of the surrounding code. Keep code readable and avoid unnecessary cleverness.

The project compiles with `-Wall -Wextra -Wno-unused-parameter`; avoid introducing new warnings. Do not add unrelated formatting changes.

### 7. Write clear and meaningful commit messages

Write concise, descriptive commit messages explaining what changed. A good example is:

```text
Fix region selector crash on multi-monitor setups
```

Avoid vague messages such as `update`, `fix`, or `changes`. For complicated changes, add a short body explaining why the change was needed and any important implementation details.

### 8. Test your changes before submitting a pull request

Build the project and exercise the affected workflows before opening a pull request. Include testing details in your pull request description, including your environment and any limitations. Do not claim something was tested if it was not.

### 9. Do not break existing functionality

Your change should not introduce regressions. Test related features, not just the specific path you modified. If an intentional behavior change is required, discuss it with maintainers first and document it clearly in your pull request.

### 10. Write a proper pull request description explaining what, why, and how

Every pull request should clearly explain:

- **What** changed
- **Why** the change is needed
- **How** it was implemented
- How it was tested
- Any known limitations or follow-up work

Link the related issue when applicable. Include screenshots or short recordings for UI changes.

### 11. Do not submit unrelated changes in a pull request

Keep your diff limited to the scope of the pull request. Remove debug prints, temporary files, commented-out code, unrelated formatting changes, and accidental edits before requesting review. If you find an unrelated bug, report it separately instead of fixing it in the same pull request.

### 12. Be respectful towards maintainers and contributors

Treat everyone with respect and professionalism. Assume good faith, give constructive feedback, and keep discussions focused on the work. Harassment, personal attacks, discrimination, and hostile behavior are not acceptable.

### 13. Do not spam maintainers for reviews or merges

Maintainers review contributions as time permits. After opening a pull request, wait a reasonable amount of time before asking for an update. Avoid repeated comments, mentions, direct messages, or requests for merges. A single polite follow-up after some time is enough.

### 14. Address review comments properly

Read review feedback carefully, respond to comments, and make the requested changes or explain clearly why you disagree. Push updates to the same pull request branch and let reviewers know when the changes are ready for another look. Do not ignore review comments or mark them resolved without addressing them.

### 15. Do not push directly to `main` or `master` without permission

All changes should go through a fork and pull request unless a maintainer explicitly gives you permission to push directly. Keep your work on a feature or fix branch. Never force-push to `main` or `master`.

### 16. Do not self-merge pull requests without permission

Only maintainers merge pull requests unless they explicitly authorize you to do so. Even if your pull request is approved, do not merge it yourself without permission.

### 17. Do not introduce unnecessary dependencies

Prefer the C++ standard library and libraries already used by the project, such as GTK3, GLib, and GStreamer. If a new dependency is truly necessary, explain why in the issue or pull request, check its license and packaging impact, and update the build files and documentation accordingly. Keep `install.sh` dependencies in mind.

### 18. Respect the project's license and Code of Conduct

Wiki-Record is licensed under the Non-Commercial license. Only submit work you created or work that is compatible with the project's license. Preserve copyright and license notices. Selling, reselling, or any commercial use of this project without prior written permission from the author is strictly prohibited, and violators will face legal action. Follow the project's Code of Conduct and these behavioral expectations in all project spaces, including issues, pull requests, and discussions.

### 19. Give proper credit to other contributors

Credit co-authors, bug reporters, reviewers, and anyone whose code or ideas you build on. Use commit trailers such as `Co-authored-by:` when appropriate. Do not remove or alter existing attribution.

### 20. Keep your fork and feature branch updated

Regularly sync your fork with upstream and keep your feature branch based on the latest `master`:

```bash
git fetch upstream
git checkout master
git merge --ff-only upstream/master
git push origin master

git checkout your-branch
git rebase upstream/master
```

Run `git rebase upstream/master` only on your own unshared branch. If the branch is shared, merge upstream changes instead of rewriting shared history. Update dependencies and re-test after syncing.

### 21. Resolve merge conflicts before requesting a review

Resolve conflicts locally, rebuild the project, and re-test your changes before asking for review. Never leave conflict markers in committed files. If you are unsure how to resolve a conflict, ask for guidance in the issue or pull request.

### 22. Do not create duplicate pull requests for the same issue

Before opening a pull request, check whether another open pull request already addresses the same issue. If one exists, coordinate with its author or add useful input instead of opening a duplicate. Close your own duplicate pull request with a short explanation if you discover one.

### 23. Do not force-push or rewrite shared branch history without a valid reason or permission

Avoid force-pushing to shared branches or branches other people are working on. Rewriting history on your own unshared feature branch may be acceptable when rebasing, but explain why if it affects an active review. Never force-push to `main` or `master`. When in doubt, ask maintainers first.

### 24. Respect the maintainers' final decisions

Maintainers may accept, decline, defer, or close a contribution based on project scope, quality, priorities, or long-term maintenance impact. You are welcome to discuss decisions respectfully, but the maintainers have the final say.

### 25. Prioritize quality over quantity

Focus on meaningful, well-tested contributions rather than increasing your contribution count. Small, thoughtful fixes and improvements are more valuable than many low-quality pull requests. Take the time to understand the code, write clear changes, and follow through on review feedback.

---

## Contribution Workflow

A typical contribution follows these steps:

1. Read this guide and check existing issues and pull requests.
2. Open or find the relevant issue.
3. Discuss your approach with maintainers and wait for explicit approval before implementing.
4. Keep your fork and local `master` branch updated.
5. Create a focused feature or fix branch.
6. Make the smallest clean change that solves the issue.
7. Follow the project's coding conventions.
8. Build and test your changes.
9. Commit with clear, meaningful commit messages.
10. Sync with upstream and resolve any conflicts.
11. Push your branch to your fork.
12. Open a pull request with a clear description.
13. Respond to review comments and make requested changes.
14. Wait for a maintainer to review and merge or close the pull request.
15. After merge, update your fork and delete the merged branch if you no longer need it.

---

## Pull Request Description Template

You can use this template when opening a pull request:

```markdown
## Summary

Briefly describe what this pull request changes.

## Related Issue

Fixes #<issue-number>

## What Changed

- ...
- ...

## Why

Explain the problem this solves or the reason for the change.

## How

Describe the implementation approach and any important design choices.

## Testing

- [ ] Built successfully with CMake
- [ ] Tested the changed workflow
- [ ] Checked related functionality for regressions
- [ ] Tested on: <distribution, desktop, X11/Wayland>

## Screenshots or Recordings

Add screenshots or a short recording if the change affects the UI.

## Notes

List any known limitations, follow-up work, or open questions.
```

---

## License

By contributing to Wiki-Record, you agree that your contributions will be licensed under the project's Non-Commercial license, and you confirm that the work you submit is your own or that you have permission to contribute it. Selling or commercially exploiting this project or your contributions without prior written permission from the author is strictly prohibited. See [`LICENSE`](LICENSE) for details.

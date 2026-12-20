#!/usr/bin/env bash
# Wiki-Record installer for Ubuntu / Debian (and derivatives).
#   ./install.sh            system-wide install to /usr/local (uses sudo when needed)
#   ./install.sh --user     per-user install to ~/.local (no root needed for the install step)
#   ./install.sh --no-deps  skip the apt dependency step
# Recordings and settings are never touched.
set -euo pipefail

SRC_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
MODE=system
INSTALL_DEPS=1
for a in "$@"; do
  case "$a" in
    --user) MODE=user ;;
    --no-deps) INSTALL_DEPS=0 ;;
    -h|--help) sed -n '2,6p' "$0"; exit 0 ;;
    *) echo "Unknown option: $a (try --help)" >&2; exit 2 ;;
  esac
done

err()  { echo "error: $*" >&2; exit 1; }
info() { echo "==> $*"; }

[ "$(id -u)" -eq 0 ] && IS_ROOT=1 || IS_ROOT=0
if [ "$MODE" = user ]; then
  PREFIX="${PREFIX:-$HOME/.local}"
  SUDO=""
else
  PREFIX="${PREFIX:-/usr/local}"
  if [ "$IS_ROOT" -eq 1 ]; then SUDO=""; else
    command -v sudo >/dev/null 2>&1 || err "system install needs root: run with sudo, or use ./install.sh --user"
    SUDO="sudo"
  fi
fi
MANIFEST="$PREFIX/share/wiki-record/install_manifest.txt"

# --- 1. platform check ------------------------------------------------------
if [ -r /etc/os-release ]; then . /etc/os-release; fi
case "${ID:-} ${ID_LIKE:-}" in
  *debian*|*ubuntu*) ;;
  *) echo "warning: this installer targets Ubuntu/Debian (found: ${PRETTY_NAME:-unknown}). Continuing without apt." >&2
     INSTALL_DEPS=0 ;;
esac

# --- 2. detect existing installations ----------------------------------------
EXISTING=()
for p in /usr/local /usr "$HOME/.local"; do
  [ -x "$p/bin/wiki-record" ] && EXISTING+=("$p")
done
if [ "${#EXISTING[@]}" -gt 0 ]; then
  info "Existing Wiki-Record found in: ${EXISTING[*]}"
  info "Your recordings and settings (~/.config/wiki-record) will be kept."
fi
for p in "${EXISTING[@]:-}"; do
  [ -n "$p" ] && [ "$p" != "$PREFIX" ] && echo "note: another copy exists in $p; the one in $PREFIX/bin may be shadowed depending on PATH." >&2
done

# --- 3. dependencies ----------------------------------------------------------
DEPS=(build-essential cmake pkg-config libgtk-3-dev libgstreamer1.0-dev libgstreamer-plugins-base1.0-dev
      libx11-dev libayatana-appindicator3-dev
      gstreamer1.0-tools gstreamer1.0-plugins-base gstreamer1.0-plugins-good gstreamer1.0-plugins-bad
      gstreamer1.0-plugins-ugly gstreamer1.0-libav gstreamer1.0-x gstreamer1.0-pulseaudio gstreamer1.0-pipewire
      pulseaudio-utils xdg-desktop-portal)
if [ "$INSTALL_DEPS" -eq 1 ]; then
  MISSING=()
  for d in "${DEPS[@]}"; do dpkg -s "$d" >/dev/null 2>&1 || MISSING+=("$d"); done
  if [ "${#MISSING[@]}" -gt 0 ]; then
    info "Installing dependencies: ${MISSING[*]}"
    if [ "$IS_ROOT" -eq 1 ]; then SUDO_APT=""; else
      command -v sudo >/dev/null 2>&1 || err "need root to install packages. Run: sudo apt install ${MISSING[*]}"
      SUDO_APT="sudo"
    fi
    $SUDO_APT apt-get update || err "apt-get update failed (check your network connection)"
    $SUDO_APT apt-get install -y "${MISSING[@]}" || err "could not install: ${MISSING[*]}"
  else
    info "All dependencies already installed."
  fi
fi
for t in cmake g++ pkg-config; do command -v "$t" >/dev/null 2>&1 || err "'$t' not found. Install it (sudo apt install build-essential cmake pkg-config) or drop --no-deps."; done
for m in gtk+-3.0 gstreamer-1.0; do
  pkg-config --exists "$m" || err "development files for $m are missing (sudo apt install libgtk-3-dev libgstreamer1.0-dev)."
done

# --- 4. build in a temp dir (the old install is untouched if this fails) -----
BUILD_DIR="$(mktemp -d "${TMPDIR:-/tmp}/wiki-record-build.XXXXXX")"
trap 'rm -rf "$BUILD_DIR"' EXIT
info "Building…"
cmake -S "$SRC_DIR" -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$PREFIX" >"$BUILD_DIR/cmake.log" 2>&1 \
  || { tail -20 "$BUILD_DIR/cmake.log" >&2; err "configuration failed (log above)"; }
cmake --build "$BUILD_DIR" -j"$(nproc)" >"$BUILD_DIR/build.log" 2>&1 \
  || { tail -30 "$BUILD_DIR/build.log" >&2; err "build failed (log above); the existing installation was not changed"; }

# --- 5. safely replace the old version ----------------------------------------
BACKUP="$(mktemp -d "${TMPDIR:-/tmp}/wiki-record-backup.XXXXXX")"
restore() {
  echo "error: installation failed, restoring previous version" >&2
  if [ -f "$BACKUP/install_manifest.txt" ]; then
    while IFS= read -r f; do
      [ -e "$BACKUP/files$f" ] && $SUDO install -D -m 0755 "$BACKUP/files$f" "$f"
    done < "$BACKUP/install_manifest.txt"
    $SUDO install -D -m 0644 "$BACKUP/install_manifest.txt" "$MANIFEST"
  fi
}
if [ -f "$MANIFEST" ]; then
  info "Replacing existing installation in $PREFIX"
  cp "$MANIFEST" "$BACKUP/install_manifest.txt"
  while IFS= read -r f; do
    [ -f "$f" ] && { mkdir -p "$BACKUP/files$(dirname "$f")"; cp -p "$f" "$BACKUP/files$f"; }
  done < "$MANIFEST"
  trap 'restore; rm -rf "$BUILD_DIR" "$BACKUP"' ERR
  while IFS= read -r f; do $SUDO rm -f "$f"; done < "$MANIFEST"
fi

info "Installing to $PREFIX"
$SUDO cmake --install "$BUILD_DIR" >"$BUILD_DIR/install.log" 2>&1 || { tail -20 "$BUILD_DIR/install.log" >&2; false; }
$SUDO install -D -m 0644 "$BUILD_DIR/install_manifest.txt" "$MANIFEST"
# the manifest lists itself last so the uninstaller removes it too
echo "$MANIFEST" | $SUDO tee -a "$MANIFEST" >/dev/null
trap - ERR
rm -rf "$BACKUP"

command -v update-desktop-database >/dev/null 2>&1 && $SUDO update-desktop-database "$PREFIX/share/applications" >/dev/null 2>&1 || true
command -v gtk-update-icon-cache  >/dev/null 2>&1 && $SUDO gtk-update-icon-cache -q -t -f "$PREFIX/share/icons/hicolor" >/dev/null 2>&1 || true

info "Wiki-Record installed. Launch it from the application menu or run: wiki-record"
case ":$PATH:" in *":$PREFIX/bin:"*) ;; *) echo "note: $PREFIX/bin is not on your PATH; add it to run 'wiki-record' from a terminal." ;; esac

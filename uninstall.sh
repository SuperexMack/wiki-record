#!/usr/bin/env bash
# Wiki-Record uninstaller.
#   ./uninstall.sh [--user]               remove the application only (recordings + settings are kept)
#   ./uninstall.sh --remove-settings      also delete ~/.config/wiki-record
#   ./uninstall.sh --remove-recordings    also delete the recordings folder (asks for confirmation)
set -euo pipefail

MODE=system; RM_SETTINGS=0; RM_REC=0
for a in "$@"; do
  case "$a" in
    --user) MODE=user ;;
    --remove-settings) RM_SETTINGS=1 ;;
    --remove-recordings) RM_REC=1 ;;
    -h|--help) sed -n '2,5p' "$0"; exit 0 ;;
    *) echo "Unknown option: $a (try --help)" >&2; exit 2 ;;
  esac
done
info() { echo "==> $*"; }

if [ "$MODE" = user ]; then PREFIX="${PREFIX:-$HOME/.local}"; SUDO=""; else
  PREFIX="${PREFIX:-/usr/local}"
  if [ "$(id -u)" -eq 0 ]; then SUDO=""; else SUDO="sudo"; fi
fi
MANIFEST="$PREFIX/share/wiki-record/install_manifest.txt"

# stop a running instance first (finishes any active recording)
command -v wiki-record >/dev/null 2>&1 && wiki-record --quit >/dev/null 2>&1 || true

if [ -f "$MANIFEST" ]; then
  info "Removing application files listed in $MANIFEST"
  while IFS= read -r f; do $SUDO rm -f "$f"; done < "$MANIFEST"
  for d in "$PREFIX/share/doc/wiki-record" "$PREFIX/share/wiki-record"; do $SUDO rmdir "$d" 2>/dev/null || true; done
  command -v update-desktop-database >/dev/null 2>&1 && $SUDO update-desktop-database "$PREFIX/share/applications" >/dev/null 2>&1 || true
  command -v gtk-update-icon-cache  >/dev/null 2>&1 && $SUDO gtk-update-icon-cache -q -t -f "$PREFIX/share/icons/hicolor" >/dev/null 2>&1 || true
else
  echo "No Wiki-Record installation found in $PREFIX (try ./uninstall.sh --user, or set PREFIX=...)." >&2
fi

CONF_DIR="${XDG_CONFIG_HOME:-$HOME/.config}/wiki-record"
if [ "$RM_REC" -eq 1 ]; then
  REC_DIR=""
  [ -f "$CONF_DIR/config.ini" ] && REC_DIR="$(sed -n 's/^output_dir=//p' "$CONF_DIR/config.ini" | head -1)"
  if [ -z "$REC_DIR" ]; then
    VIDEOS="$(xdg-user-dir VIDEOS 2>/dev/null || echo "$HOME")"
    REC_DIR="$VIDEOS/Wiki-Record"
  fi
  if [ -d "$REC_DIR" ]; then
    read -r -p "Permanently delete ALL files in '$REC_DIR'? Type 'yes' to confirm: " ans
    if [ "$ans" = yes ]; then rm -rf -- "$REC_DIR"; info "Deleted $REC_DIR"; else info "Recordings kept."; fi
  fi
fi
if [ "$RM_SETTINGS" -eq 1 ]; then rm -rf -- "$CONF_DIR"; info "Deleted settings ($CONF_DIR)"; fi

# Rule installed from Settings -> Grant input access (Wayland click sound).
RULE="/etc/udev/rules.d/70-wiki-record-input.rules"
if [ -f "$RULE" ]; then
  if [ "$(id -u)" -eq 0 ]; then
    rm -f "$RULE"
    command -v udevadm >/dev/null 2>&1 && udevadm control --reload-rules >/dev/null 2>&1 || true
  elif command -v sudo >/dev/null 2>&1; then
    sudo rm -f "$RULE" || true
    command -v udevadm >/dev/null 2>&1 && sudo udevadm control --reload-rules >/dev/null 2>&1 || true
  fi
fi

info "Application removed."
[ "$RM_SETTINGS" -eq 1 ] || info "Settings kept in $CONF_DIR"
[ "$RM_REC" -eq 1 ] || info "Recordings kept (use --remove-recordings to delete them)"

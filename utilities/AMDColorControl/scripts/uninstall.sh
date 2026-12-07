#!/bin/bash
#
# Remove the app and the LaunchAgent, restore the original gamma table and
# optionally keep the profiles.
#
# Usage:
#   ./scripts/uninstall.sh              # restaura el color y borra todo
#   ./scripts/uninstall.sh --keep-config  # conserva perfiles y estado
#
set -euo pipefail

SUPPORT="$HOME/Library/Application Support/AMDColorControl"
APP_DEST="$HOME/Applications/AMDColorControl.app"
PLIST="$HOME/Library/LaunchAgents/com.harvey.amdcolorcontrol.plist"
KEEP=0

while [[ $# -gt 0 ]]; do
  case "$1" in
    --keep-config) KEEP=1; shift ;;
    --help|-h)
      sed -n '2,11p' "$0" | sed 's/^# \{0,1\}//'
      exit 0
      ;;
    *) echo "error: opción desconocida: $1" >&2; exit 2 ;;
  esac
done

if [[ -x "$SUPPORT/bin/amdcolorctl" ]]; then
  echo "==> Restaurando color"
  "$SUPPORT/bin/amdcolorctl" reset || true
fi

echo "==> Retirando LaunchAgent"
launchctl bootout "gui/$(id -u)" "$PLIST" >/dev/null 2>&1 || true
rm -f "$PLIST"

echo "==> Retirando app"
rm -rf "$APP_DEST"

if [[ $KEEP -eq 1 ]]; then
  rm -rf "$SUPPORT/bin"
  echo "Conservado: $SUPPORT (perfiles y estado)"
else
  rm -rf "$SUPPORT"
  echo "Borrado: $SUPPORT"
fi

echo "Desinstalado."

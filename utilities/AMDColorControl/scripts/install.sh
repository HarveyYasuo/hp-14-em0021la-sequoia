#!/bin/bash
#
# Install the app for the current user and a LaunchAgent that reapplies the
# saved profile at login.
#
# No sudo, no kext, no change to the EFI.
#
# Usage:
#   ./scripts/install.sh
#   ./scripts/install.sh --no-agent   # app + CLI only
#
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SUPPORT="$HOME/Library/Application Support/AMDColorControl"
APP_DEST="$HOME/Applications/AMDColorControl.app"
BIN="$SUPPORT/bin/amdcolorctl"
PLIST="$HOME/Library/LaunchAgents/com.harvey.amdcolorcontrol.plist"
AGENT=1

while [[ $# -gt 0 ]]; do
  case "$1" in
    --no-agent) AGENT=0; shift ;;
    --help|-h)
      sed -n '2,12p' "$0" | sed 's/^# \{0,1\}//'
      exit 0
      ;;
    *) echo "error: opción desconocida: $1" >&2; exit 2 ;;
  esac
done

"$ROOT/scripts/build.sh"

echo "==> Instalando en ~/Applications"
mkdir -p "$HOME/Applications" "$SUPPORT/bin" "$HOME/Library/LaunchAgents"
rm -rf "$APP_DEST"
/usr/bin/ditto "$ROOT/build/AMDColorControl.app" "$APP_DEST"
cp "$ROOT/build/amdcolorctl" "$BIN"
chmod +x "$BIN"

if [[ $AGENT -eq 0 ]]; then
  echo "OK: app y CLI instalados (sin LaunchAgent)."
  exit 0
fi

echo "==> Configurando LaunchAgent"
launchctl bootout "gui/$(id -u)" "$PLIST" >/dev/null 2>&1 || true

cat > "$PLIST" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>Label</key>
    <string>com.harvey.amdcolorcontrol</string>
    <key>ProgramArguments</key>
    <array>
        <string>$BIN</string>
        <string>login</string>
        <string>--quiet</string>
    </array>
    <key>RunAtLoad</key>
    <true/>
    <key>ProcessType</key>
    <string>Background</string>
    <key>StandardOutPath</key>
    <string>$SUPPORT/login.log</string>
    <key>StandardErrorPath</key>
    <string>$SUPPORT/login.err.log</string>
</dict>
</plist>
EOF
chmod 644 "$PLIST"

if ! launchctl bootstrap "gui/$(id -u)" "$PLIST" 2>/dev/null; then
  launchctl load -w "$PLIST"
fi
launchctl kickstart -k "gui/$(id -u)/com.harvey.amdcolorcontrol" >/dev/null 2>&1 || true

echo
echo "Instalado:"
echo "  App:   $APP_DEST"
echo "  CLI:   $BIN"
echo "  Agent: $PLIST"
echo
echo "Abre la app desde ~/Applications o ejecuta:"
echo "  \"$BIN\" apply --profile adrenalin"

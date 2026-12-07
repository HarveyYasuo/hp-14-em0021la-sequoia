#!/bin/bash
#
# Build the CLI and the .app bundle with the Command Line Tools.
# No Xcode project and no external dependency.
#
# Usage:
#   ./scripts/build.sh
#   BUILD_DIR=/tmp/amdcolor ./scripts/build.sh
#
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="${BUILD_DIR:-$ROOT/build}"
SDK="$(xcrun --show-sdk-path)"
ARCH="$(uname -m)"
TARGET="$ARCH-apple-macos13.0"
CORE=("$ROOT/Sources/Core/"*.swift)

if ! command -v swiftc >/dev/null 2>&1; then
  echo "error: swiftc no está disponible. Instala las Command Line Tools." >&2
  exit 1
fi

mkdir -p "$BUILD"

echo "==> CLI amdcolorctl"
swiftc \
  -O -swift-version 5 \
  -target "$TARGET" -sdk "$SDK" \
  "${CORE[@]}" "$ROOT/Sources/CLI/main.swift" \
  -framework CoreGraphics \
  -o "$BUILD/amdcolorctl"

echo "==> App AMDColorControl.app"
APP="$BUILD/AMDColorControl.app"
rm -rf "$APP"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"

swiftc \
  -O -swift-version 5 -parse-as-library \
  -target "$TARGET" -sdk "$SDK" \
  "${CORE[@]}" "$ROOT/Sources/App/"*.swift \
  -framework SwiftUI -framework AppKit -framework CoreGraphics \
  -o "$APP/Contents/MacOS/AMDColorControl"

cp "$ROOT/Resources/Info.plist" "$APP/Contents/Info.plist"

if command -v codesign >/dev/null 2>&1; then
  if ! codesign --force --deep --sign - "$APP" >/dev/null 2>&1; then
    echo "warning: no se pudo firmar ad-hoc el .app; se puede ejecutar localmente." >&2
  fi
fi

echo
echo "OK: $BUILD/amdcolorctl"
echo "OK: $APP"
echo
echo "Prueba rápida:"
echo "  $BUILD/amdcolorctl status"
echo "  $BUILD/amdcolorctl selftest"

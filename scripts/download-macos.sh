#!/bin/bash
#
# Download the official macOS installer from Apple.
#
# No Apple software is stored in this repository. This script only invokes
# Apple's own softwareupdate tool on a Mac.
#
# Usage:
#   ./scripts/download-macos.sh              # tested version (15.8.3)
#   ./scripts/download-macos.sh 15.8.3
#   ./scripts/download-macos.sh --list       # show versions Apple offers
#
set -euo pipefail

DEFAULT_VERSION="15.8.3"          # Sequoia 24H241, the build validated on this laptop
EXPECTED_APP="/Applications/Install macOS Sequoia.app"

usage() {
  cat <<EOF
Usage: $0 [VERSION|--list|--help]

  VERSION   macOS full-installer version, e.g. 15.8.3
  --list    list the full installers offered by Apple
  --help    this help

Environment:
  MACOS_VERSION   same as VERSION (default: $DEFAULT_VERSION)
EOF
}

case "${1:-}" in
  --help|-h) usage; exit 0 ;;
  --list)
    if [[ "$(uname -s)" != "Darwin" ]]; then
      echo "error: --list uses softwareupdate and must run on macOS" >&2
      exit 1
    fi
    softwareupdate --list-full-installers
    exit 0
    ;;
  "") VERSION="${MACOS_VERSION:-$DEFAULT_VERSION}" ;;
  *)  VERSION="$1" ;;
esac

if [[ "$(uname -s)" != "Darwin" ]]; then
  echo "error: this script must run on macOS (it calls softwareupdate)." >&2
  echo "Download the installer from Apple on a Mac, then use its InstallAssistant." >&2
  exit 1
fi

echo "==> Requesting macOS $VERSION from Apple"
echo "    This downloads several GB. It can take a long time."
softwareupdate --fetch-full-installer --full-installer-version "$VERSION"

if [[ -d "$EXPECTED_APP" ]]; then
  echo
  echo "OK: $EXPECTED_APP"
  if [[ -f "$EXPECTED_APP/Contents/Info.plist" ]]; then
    /usr/bin/defaults read "$EXPECTED_APP/Contents/Info" CFBundleShortVersionString 2>/dev/null \
      | sed 's/^/    CFBundleShortVersionString: /' || true
    /usr/bin/defaults read "$EXPECTED_APP/Contents/Info" DTPlatformVersion 2>/dev/null \
      | sed 's/^/    DTPlatformVersion: /' || true
  fi
  echo
  echo "Next: create the USB installer with Apple's createinstallmedia, or use"
  echo "OpenCore's recovery image. See INSTALL.md."
else
  echo "error: installer not found at $EXPECTED_APP" >&2
  echo "Check 'softwareupdate --list-full-installers' and the exact version." >&2
  exit 1
fi

#!/bin/bash
#
# Copy an assembled EFI to a mounted EFI System Partition.
#
# This is deliberately conservative: it backs up the existing EFI folder and
# asks for confirmation. Keep a bootable USB with the old EFI at hand.
#
# Usage:
#   ./scripts/install-to-esp.sh --esp /Volumes/EFI --source dist/EFI
#   ./scripts/install-to-esp.sh --esp /Volumes/EFI --source dist/EFI --yes
#
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ESP=""
SOURCE="$ROOT/dist/EFI"
ASSUME_YES=0

usage() { sed -n '2,13p' "$0" | sed 's/^# \{0,1\}//'; }

while [[ $# -gt 0 ]]; do
  case "$1" in
    --esp) ESP="${2:-}"; shift 2 ;;
    --source) SOURCE="${2:-}"; shift 2 ;;
    --yes|-y) ASSUME_YES=1; shift ;;
    --help|-h) usage; exit 0 ;;
    *) echo "error: unknown argument $1" >&2; usage; exit 2 ;;
  esac
done

if [[ -z "$ESP" || ! -d "$ESP" ]]; then
  echo "error: --esp must be a mounted EFI partition, e.g. /Volumes/EFI" >&2
  echo "Mount it first: diskutil list; sudo diskutil mount diskXsY" >&2
  exit 1
fi
if [[ ! -d "$SOURCE" ]]; then
  echo "error: source EFI not found: $SOURCE" >&2
  echo "Run ./scripts/assemble-efi.sh first." >&2
  exit 1
fi

if [[ ! -f "$SOURCE/OC/config.plist" ]]; then
  echo "error: $SOURCE does not look like an EFI (no OC/config.plist)" >&2
  exit 1
fi

echo "ESP:    $ESP"
echo "Source: $SOURCE"
echo
echo "The existing EFI folder, if any, will be renamed, not deleted."
if [[ $ASSUME_YES -eq 0 ]]; then
  read -r -p "Type INSTALL to continue: " answer
  [[ "$answer" == "INSTALL" ]] || { echo "aborted"; exit 1; }
fi

if [[ -d "$ESP/EFI" ]]; then
  backup="$ESP/EFI.backup-$(date +%Y%m%d-%H%M%S)"
  echo "==> Backing up to $backup"
  mv "$ESP/EFI" "$backup"
fi

echo "==> Copying"
mkdir -p "$ESP/EFI"
rsync -a "$SOURCE/" "$ESP/EFI/"
sync

echo "==> Verifying"
if [[ -f "$ESP/EFI/OC/config.plist" ]]; then
  plutil -lint "$ESP/EFI/OC/config.plist" >/dev/null && echo "  config.plist OK"
else
  echo "error: copy did not produce OC/config.plist" >&2
  exit 1
fi

echo
echo "Done. Reboot and select OpenCore. If it fails, restore the backup folder name."

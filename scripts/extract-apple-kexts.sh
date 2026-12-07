#!/bin/bash
#
# Copy the two Apple kexts that the legacy Wi-Fi stack needs from a donor
# that you own, into local/apple/. They are NOT redistributed by this repo.
#
# Usage:
#   ./scripts/extract-apple-kexts.sh --from /path/to/donor
#   ./scripts/extract-apple-kexts.sh --from "/Volumes/Install macOS Monterey"
#   ./scripts/extract-apple-kexts.sh            # tries the running macOS first
#
# Donor layouts accepted:
#   - a directory containing IOSkywalkFamily.kext and IO80211FamilyLegacy.kext
#   - a mounted macOS volume (searches System/Library/Extensions and payloads)
#   - an existing working EFI/OC/Kexts directory
#
# Expected binaries (the ones validated on this laptop):
#   IOSkywalkFamily     0484ecd97d1bdb8759aef72661c196cda4309697eea1945a4a3c4d5e6d7e5e5b
#   IO80211FamilyLegacy ac2dc15b77f8eaf97b71b34c5d0e1b59f862bfeac618396449306e1837e73894
#
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$ROOT/local/apple"
DONOR=""
FORCE=0

IOSKY_ID="com.apple.iokit.IOSkywalkFamily"
IO80211_ID="com.apple.iokit.IO80211FamilyLegacy"
IOSKY_SHA="0484ecd97d1bdb8759aef72661c196cda4309697eea1945a4a3c4d5e6d7e5e5b"
IO80211_SHA="ac2dc15b77f8eaf97b71b34c5d0e1b59f862bfeac618396449306e1837e73894"

usage() {
  sed -n '2,24p' "$0" | sed 's/^# \{0,1\}//'
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    --from) DONOR="${2:-}"; shift 2 ;;
    --out)  OUT="${2:-}"; shift 2 ;;
    --force) FORCE=1; shift ;;
    --help|-h) usage; exit 0 ;;
    *) echo "error: unknown argument: $1" >&2; usage; exit 2 ;;
  esac
done

mkdir -p "$OUT"

plist_id() {
  /usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$1/Contents/Info.plist" 2>/dev/null || true
}

bin_path() {
  local k="$1"
  for p in "$k/Contents/MacOS/"*; do
    [[ -f "$p" ]] && { echo "$p"; return 0; }
  done
  return 1
}

copy_one() {
  local src="$1" want_id="$2" want_sha="$3"
  local name id bin dst sha
  name="$(basename "$src")"
  id="$(plist_id "$src")"
  if [[ "$id" != "$want_id" ]]; then
    echo "skip: $src has bundle id '$id' (want $want_id)" >&2
    return 1
  fi
  if ! bin="$(bin_path "$src")"; then
    echo "skip: $src is a stub (no Contents/MacOS binary)." >&2
    echo "      Modern macOS ships this code in the kernel collection;" >&2
    echo "      you need the legacy standalone bundle from a donor." >&2
    return 1
  fi
  dst="$OUT/$name"
  rm -rf "$dst"
  /usr/bin/ditto "$src" "$dst"
  sha="$(shasum -a 256 "$dst/Contents/MacOS/$(basename "$bin")" | awk '{print $1}')"
  echo "added: $name"
  echo "       binary sha256: $sha"
  if [[ "$sha" != "$want_sha" && $FORCE -eq 0 ]]; then
    echo "warning: hash differs from the validated one ($want_sha)." >&2
    echo "         Re-run with --force only if you know this donor is compatible." >&2
  fi
  return 0
}

find_kexts() {
  local base="$1"
  # Direct children first (fast path).
  find "$base" -maxdepth 6 -type d \
    \( -name 'IOSkywalkFamily.kext' -o -name 'IO80211FamilyLegacy.kext' \) \
    -prune -print 2>/dev/null
}

found_sky=0
found_80211=0

if [[ -n "$DONOR" ]]; then
  if [[ ! -e "$DONOR" ]]; then
    echo "error: donor not found: $DONOR" >&2
    exit 1
  fi
  echo "==> Searching donor: $DONOR"
  while IFS= read -r k; do
    [[ -z "$k" ]] && continue
    id="$(plist_id "$k")"
    if [[ "$id" == "$IOSKY_ID" ]]; then
      copy_one "$k" "$IOSKY_ID" "$IOSKY_SHA" && found_sky=1 || true
    elif [[ "$id" == "$IO80211_ID" ]]; then
      copy_one "$k" "$IO80211_ID" "$IO80211_SHA" && found_80211=1 || true
    fi
  done < <(find_kexts "$DONOR")
else
  echo "==> No --from given; checking the running macOS"
  for base in /System/Library/Extensions /Library/Extensions; do
    while IFS= read -r k; do
      [[ -z "$k" ]] && continue
      id="$(plist_id "$k")"
      if [[ "$id" == "$IOSKY_ID" ]]; then
        copy_one "$k" "$IOSKY_ID" "$IOSKY_SHA" && found_sky=1 || true
      elif [[ "$id" == "$IO80211_ID" ]]; then
        copy_one "$k" "$IO80211_ID" "$IO80211_SHA" && found_80211=1 || true
      fi
    done < <(find_kexts "$base")
  done
fi

echo
if [[ $found_sky -eq 1 && $found_80211 -eq 1 ]]; then
  echo "OK: both Apple kexts are in $OUT"
  echo "Now run: ./scripts/assemble-efi.sh --with-wifi"
  exit 0
fi

cat >&2 <<EOF
Missing: $( [[ $found_sky -eq 1 ]] || echo IOSkywalkFamily.kext ) $( [[ $found_80211 -eq 1 ]] || echo IO80211FamilyLegacy.kext )

These two files are Apple binaries. This repository does not distribute them.
Ways to provide your own copy:

  1. Keep a private backup of the two kexts from the working EFI on this laptop
     (they live in EFI/OC/Kexts/ of the validated configuration) and point
     --from at that folder.

  2. Use a donor macOS install/installer you own that still ships the legacy
     standalone bundles (macOS 12/13 era), or an existing working EFI.

  3. If you do not need Wi-Fi, skip this: Ethernet and Bluetooth work without
     these files. Do not enable AirPort_RTW89.kext or the IOSkywalkFamily Block
     entry unless both kexts are present.

Validated hashes (binary):
  IOSkywalkFamily      $IOSKY_SHA
  IO80211FamilyLegacy  $IO80211_SHA
EOF
exit 1

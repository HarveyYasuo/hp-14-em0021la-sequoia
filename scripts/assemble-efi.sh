#!/bin/bash
#
# Assemble a deployable EFI from the tracked template plus the local pieces
# that cannot be redistributed (VBIOS and, optionally, the Apple Wi-Fi kexts).
#
# Usage:
#   ./scripts/assemble-efi.sh                 # requires local/vbios/ATY,bin_image.rom
#   ./scripts/assemble-efi.sh --with-wifi     # also requires local/apple/*.kext
#   ./scripts/assemble-efi.sh --no-vbios      # template only (internal display may stay black)
#   ./scripts/assemble-efi.sh --out /tmp/efi
#
# Output: dist/EFI
#
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$ROOT/dist"
WITH_WIFI=0
NO_VBIOS=0
VBIOS="$ROOT/local/vbios/ATY,bin_image.rom"

usage() { sed -n '2,15p' "$0" | sed 's/^# \{0,1\}//'; }

while [[ $# -gt 0 ]]; do
  case "$1" in
    --with-wifi) WITH_WIFI=1; shift ;;
    --no-vbios) NO_VBIOS=1; shift ;;
    --out) OUT="${2:-}"; shift 2 ;;
    --help|-h) usage; exit 0 ;;
    *) echo "error: unknown argument $1" >&2; usage; exit 2 ;;
  esac
done

if [[ $NO_VBIOS -eq 0 && ! -f "$VBIOS" ]]; then
  cat >&2 <<EOF
error: missing $VBIOS

The OEM VBIOS is AMD firmware and is not stored in this repository.
Generate it from your own firmware once:

  ./scripts/prepare-vbios.sh VFCT.bin
  # or: ./scripts/prepare-vbios.sh --from-plist /path/to/working/config.plist

If you only want the plain template (the internal panel will probably stay
black with RembrandtGfx), pass --no-vbios.
EOF
  exit 1
fi

if [[ $WITH_WIFI -eq 1 ]]; then
  for k in IOSkywalkFamily.kext IO80211FamilyLegacy.kext; do
    if [[ ! -d "$ROOT/local/apple/$k" ]]; then
      echo "error: Wi-Fi requested but local/apple/$k is missing." >&2
      echo "Run ./scripts/extract-apple-kexts.sh --from <donor> first." >&2
      exit 1
    fi
  done
fi

echo "==> Copying EFI template to $OUT/EFI"
mkdir -p "$OUT"
rsync -a --delete "$ROOT/EFI/" "$OUT/EFI/"

if [[ $WITH_WIFI -eq 1 ]]; then
  echo "==> Adding local Apple Wi-Fi kexts"
  rsync -a "$ROOT/local/apple/IOSkywalkFamily.kext" "$OUT/EFI/OC/Kexts/"
  rsync -a "$ROOT/local/apple/IO80211FamilyLegacy.kext" "$OUT/EFI/OC/Kexts/"
fi

echo "==> Patching config.plist"
python3 - "$OUT/EFI/OC/config.plist" "$VBIOS" "$NO_VBIOS" "$WITH_WIFI" <<'PY'
import os, plistlib, sys
cfg, vbios, no_vbios, with_wifi = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4])
p = plistlib.load(open(cfg, 'rb'))

dev = 'PciRoot(0x1)/Pci(0x8,0x1)/Pci(0x0,0x0)'
props = p['DeviceProperties']['Add'].setdefault(dev, {})
if not no_vbios:
    props['ATY,bin_image'] = open(vbios, 'rb').read()
    print('  VBIOS:', len(props['ATY,bin_image']), 'bytes')
else:
    props.pop('ATY,bin_image', None)
    print('  VBIOS: omitted (--no-vbios)')

wifi = {
    'IOSkywalkFamily.kext', 'IO80211FamilyLegacy.kext', 'AMFIPass.kext',
    'AirPort_RTW89.kext',
    'AirPort_RTW89.kext/Contents/PlugIns/AirPortRTW89Front.kext',
}
for k in p['Kernel']['Add']:
    if k.get('BundlePath') in wifi:
        k['Enabled'] = bool(with_wifi)
for b in p['Kernel'].get('Block', []):
    if b.get('Identifier') == 'com.apple.iokit.IOSkywalkFamily':
        b['Enabled'] = bool(with_wifi)
print('  Wi-Fi stack:', 'enabled' if with_wifi else 'disabled')

plistlib.dump(p, open(cfg, 'wb'), sort_keys=False)
PY

echo "==> Validating"
VALIDATOR="$ROOT/tools/ocvalidate"
if [[ -x "$VALIDATOR" ]]; then
  "$VALIDATOR" "$OUT/EFI/OC/config.plist"
else
  echo "warning: tools/ocvalidate not found; skipping schema validation." >&2
  plutil -lint "$OUT/EFI/OC/config.plist"
fi

cat <<EOF

EFI assembled at: $OUT/EFI

Next:
  ./scripts/set-smbios.sh --config "$OUT/EFI/OC/config.plist" SERIAL MLB UUID ROM
  ./scripts/install-to-esp.sh --esp /Volumes/EFI --source "$OUT/EFI"

Keep the fallback USB you used to install. Do not overwrite the only working EFI.
EOF

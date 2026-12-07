#!/bin/bash
#
# Build local/vbios/ATY,bin_image.rom from your own firmware.
#
# The VBIOS is AMD firmware and is NOT redistributed by this repository.
# This script never downloads it. It uses data you already own:
#
#   ./scripts/prepare-vbios.sh VFCT.bin
#       VFCT.bin is the ACPI VFCT table, e.g. copied on Linux from
#       /sys/firmware/acpi/tables/VFCT
#
#   ./scripts/prepare-vbios.sh --from-plist /path/to/working/config.plist
#       Recover ATY,bin_image from an existing working OpenCore config.
#
#   ./scripts/prepare-vbios.sh --from-rom /path/to/rom.bin
#       Use a ROM you already extracted.
#
# Options:
#   --vram-mb N     UMA carve-out in MB (default 512, the value validated here)
#   --bus-width N   memory bus width in bits (default 64, the value validated here)
#   --out PATH      output ROM (default local/vbios/ATY,bin_image.rom)
#
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$ROOT/local/vbios/ATY,bin_image.rom"
VRAM_MB=512
BUS_WIDTH=64
MODE=""
INPUT=""

usage() { sed -n '2,25p' "$0" | sed 's/^# \{0,1\}//'; }

while [[ $# -gt 0 ]]; do
  case "$1" in
    --from-plist) MODE=plist; INPUT="${2:-}"; shift 2 ;;
    --from-rom)   MODE=rom;   INPUT="${2:-}"; shift 2 ;;
    --vram-mb)    VRAM_MB="${2:-}"; shift 2 ;;
    --bus-width)  BUS_WIDTH="${2:-}"; shift 2 ;;
    --out)        OUT="${2:-}"; shift 2 ;;
    --help|-h)    usage; exit 0 ;;
    -*) echo "error: unknown option $1" >&2; usage; exit 2 ;;
    *)  MODE=vfct; INPUT="$1"; shift ;;
  esac
done

if [[ -z "$MODE" || -z "$INPUT" ]]; then
  usage
  exit 2
fi
if [[ ! -f "$INPUT" ]]; then
  echo "error: input not found: $INPUT" >&2
  exit 1
fi

mkdir -p "$(dirname "$OUT")"
EXPECTED_SHA="a9569698fd626ae53953ebfd40b7395f9dafd341ded5ccde5478401e87e65e0f"

case "$MODE" in
  plist)
    echo "==> Extracting ATY,bin_image from $INPUT"
    python3 - "$INPUT" "$OUT" <<'PY'
import plistlib, sys
src, out = sys.argv[1], sys.argv[2]
p = plistlib.load(open(src, 'rb'))
blob = None
for dev, props in p.get('DeviceProperties', {}).get('Add', {}).items():
    if 'ATY,bin_image' in props:
        blob = props['ATY,bin_image']
        print('found ATY,bin_image on', dev, len(blob), 'bytes')
        break
if not blob:
    sys.exit('ATY,bin_image not present in that config')
open(out, 'wb').write(blob)
PY
    ;;
  rom)
    echo "==> Copying ROM: $INPUT"
    cp "$INPUT" "$OUT"
    ;;
  vfct)
    echo "==> Extracting the 610M image from VFCT: $INPUT"
    TMP="$(mktemp -d)"
    trap 'rm -rf "$TMP"' EXIT
    python3 "$ROOT/scripts/vendor/vfct-rom.py" "$INPUT" \
      --device 0x1506 --name 610m --outdir "$TMP/roms"
    echo "==> Augmenting the ATOM tables (VRAM ${VRAM_MB} MB, ${BUS_WIDTH}-bit)"
    python3 "$ROOT/scripts/vendor/augment-rom.py" \
      "$TMP/roms/610m-73ff.rom" "$OUT" --vram-mb "$VRAM_MB" --bus-width "$BUS_WIDTH"
    ;;
esac

echo
[[ -f "$OUT" ]] || { echo "error: output was not created" >&2; exit 1; }
SIZE=$(wc -c < "$OUT" | tr -d ' ')
SHA=$(shasum -a 256 "$OUT" | awk '{print $1}')
echo "ROM:    $OUT"
echo "Size:   $SIZE bytes"
echo "SHA256: $SHA"

# Structural sanity check: option ROM signature and PCIR.
python3 - "$OUT" <<'PY'
import struct, sys
b = open(sys.argv[1], 'rb').read()
if b[:2] != b'\x55\xaa':
    sys.exit('error: no 0x55AA option-ROM signature')
pcir = struct.unpack_from('<H', b, 0x18)[0]
if b[pcir:pcir+4] != b'PCIR':
    sys.exit('error: no PCIR header')
ven, did = struct.unpack_from('<HH', b, pcir+4)
print('PCIR:   %04x:%04x' % (ven, did))
if (ven, did) != (0x1002, 0x73ff):
    print('note:   expected the patched 1002:73ff identity for Apple\'s Navi23 framebuffer')
PY

if [[ "$SHA" == "$EXPECTED_SHA" ]]; then
  echo "Match:  this is the same ROM validated on the HP 14-em0021la."
else
  echo "Note:   a different but structurally valid ROM was produced."
  echo "        That is expected if your firmware VBIOS differs."
fi
echo
echo "Next: ./scripts/assemble-efi.sh"

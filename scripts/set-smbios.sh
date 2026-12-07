#!/bin/bash
#
# Write your own SMBIOS values into an assembled config.
#
# Sharing a real serial/MLB/UUID/ROM is a bad idea: they are machine and
# account identifiers. The repository ships placeholders.
#
# Usage:
#   ./scripts/set-smbios.sh --config dist/EFI/OC/config.plist \
#       SERIAL MLB UUID ROM_HEX
#
#   ./scripts/set-smbios.sh --show [--config PATH]
#
# Generate values with GenSMBIOS (iMacPro1,1) or macserial. This script only
# stores the four values you give it.
#
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
if [[ -f "$ROOT/dist/EFI/OC/config.plist" ]]; then
  CONFIG="$ROOT/dist/EFI/OC/config.plist"
else
  CONFIG="$ROOT/EFI/OC/config.plist"
fi
SHOW=0
ARGS=()

usage() { sed -n '2,20p' "$0" | sed 's/^# \{0,1\}//'; }

while [[ $# -gt 0 ]]; do
  case "$1" in
    --config) CONFIG="${2:-}"; shift 2 ;;
    --show) SHOW=1; shift ;;
    --help|-h) usage; exit 0 ;;
    *) ARGS+=("$1"); shift ;;
  esac
done

if [[ ! -f "$CONFIG" ]]; then
  echo "error: config not found: $CONFIG" >&2
  echo "Run ./scripts/assemble-efi.sh first, or pass --config." >&2
  exit 1
fi

if [[ $SHOW -eq 1 ]]; then
  python3 - "$CONFIG" <<'PY'
import plistlib, sys
p = plistlib.load(open(sys.argv[1], 'rb'))
g = p.get('PlatformInfo', {}).get('Generic', {})
for k in ('SystemProductName', 'SystemSerialNumber', 'MLB', 'SystemUUID', 'ROM'):
    v = g.get(k)
    if isinstance(v, bytes):
        v = v.hex()
    print(f'{k}: {v}')
PY
  exit 0
fi

if [[ ${#ARGS[@]} -ne 4 ]]; then
  echo "error: expected SERIAL MLB UUID ROM_HEX" >&2
  usage
  exit 2
fi

SERIAL="${ARGS[0]}"
MLB="${ARGS[1]}"
UUID="${ARGS[2]}"
ROM="${ARGS[3]}"

if [[ ! "$SERIAL" =~ ^[A-Za-z0-9]{8,16}$ ]]; then
  echo "error: serial looks invalid: $SERIAL" >&2; exit 1
fi
if [[ ! "$MLB" =~ ^[A-Za-z0-9]{10,20}$ ]]; then
  echo "error: MLB looks invalid: $MLB" >&2; exit 1
fi
if [[ ! "$UUID" =~ ^[0-9A-Fa-f]{8}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}-[0-9A-Fa-f]{12}$ ]]; then
  echo "error: UUID must look like 00000000-0000-0000-0000-000000000000" >&2; exit 1
fi
if [[ ! "$ROM" =~ ^[0-9A-Fa-f]{12}$ ]]; then
  echo "error: ROM must be exactly 12 hex characters (6 bytes)" >&2; exit 1
fi

python3 - "$CONFIG" "$SERIAL" "$MLB" "$UUID" "$ROM" <<'PY'
import plistlib, sys
cfg, serial, mlb, uuid, rom = sys.argv[1:6]
p = plistlib.load(open(cfg, 'rb'))
g = p.setdefault('PlatformInfo', {}).setdefault('Generic', {})
g['SystemProductName'] = g.get('SystemProductName', 'iMacPro1,1')
g['SystemSerialNumber'] = serial
g['MLB'] = mlb
g['SystemUUID'] = uuid
g['ROM'] = bytes.fromhex(rom)
plistlib.dump(p, open(cfg, 'wb'), sort_keys=False)
print('written:', cfg)
PY

echo
echo "Set: serial=${SERIAL:0:4}…  MLB=${MLB:0:4}…  UUID=${UUID:0:8}…  ROM=${ROM:0:4}…"
echo "Do not commit this config. dist/ is ignored by git."

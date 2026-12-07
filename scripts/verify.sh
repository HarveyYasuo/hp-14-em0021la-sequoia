#!/bin/bash
#
# Static checks for the public tree.
#
# Usage:
#   ./scripts/verify.sh
#
# It does not touch the running system or the ESP.
#
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
FAIL=0

say()  { printf '%s\n' "$*"; }
ok()   { printf '  OK   %s\n' "$*"; }
bad()  { printf '  FAIL %s\n' "$*"; FAIL=1; }

say "== Repository: $ROOT"
say "== plist syntax"
if plutil -lint "$ROOT/EFI/OC/config.plist" >/dev/null; then
  ok "EFI/OC/config.plist"
else
  bad "EFI/OC/config.plist does not lint"
fi

say "== OpenCore schema (1.0.8)"
if [[ -x "$ROOT/tools/ocvalidate" ]]; then
  if "$ROOT/tools/ocvalidate" "$ROOT/EFI/OC/config.plist" >/tmp/ocvalidate.$$ 2>&1; then
    ok "ocvalidate: no issues"
  else
    cat /tmp/ocvalidate.$$ >&2
    bad "ocvalidate reported issues"
  fi
  rm -f /tmp/ocvalidate.$$
else
  bad "tools/ocvalidate is missing"
fi

say "== Template SMBIOS is not personalized"
if python3 - "$ROOT/EFI/OC/config.plist" <<'PY'
import plistlib, sys
p = plistlib.load(open(sys.argv[1], 'rb'))
g = p.get('PlatformInfo', {}).get('Generic', {})
serial = g.get('SystemSerialNumber', '')
mlb = g.get('MLB', '')
uuid = g.get('SystemUUID', '')
rom = g.get('ROM', b'')
ok = str(serial).startswith('CHANGE-ME') and str(mlb).startswith('CHANGE-ME')
ok = ok and str(uuid) == '00000000-0000-0000-0000-000000000000'
ok = ok and (rom in (b'', bytes(6)))
sys.exit(0 if ok else 1)
PY
then
  ok "placeholders intact (CHANGE-ME / zeros)"
else
  bad "the tracked template contains personalized SMBIOS values"
fi

say "== Apple binaries are not tracked"
APPLE=0
for k in IO80211FamilyLegacy.kext IOSkywalkFamily.kext; do
  if [[ -e "$ROOT/EFI/OC/Kexts/$k" ]]; then
    bad "$k is present in EFI/OC/Kexts (keep it in local/apple/)"
    APPLE=1
  fi
done
[[ $APPLE -eq 0 ]] && ok "no Apple kexts under EFI/"

say "== VBIOS is not embedded in the template"
if python3 - "$ROOT/EFI/OC/config.plist" <<'PY'
import plistlib, sys
p = plistlib.load(open(sys.argv[1], 'rb'))
for dev, props in p.get('DeviceProperties', {}).get('Add', {}).items():
    if 'ATY,bin_image' in props:
        sys.exit(0)
sys.exit(1)
PY
then
  bad "ATY,bin_image is present in the template config"
else
  ok "ATY,bin_image absent (assembled by script)"
fi

say "== Required template files"
for f in \
  EFI/BOOT/BOOTx64.efi EFI/OC/OpenCore.efi EFI/OC/config.plist \
  EFI/OC/Drivers/OpenHfsPlus.efi EFI/OC/Drivers/OpenRuntime.efi \
  EFI/OC/Kexts/Lilu.kext EFI/OC/Kexts/VirtualSMC.kext \
  EFI/OC/Kexts/RembrandtGfx.kext; do
  [[ -e "$ROOT/$f" ]] && ok "$f" || bad "missing $f"
done

say "== Checksums"
if command -v shasum >/dev/null; then
  ( cd "$ROOT" && \
    find . -type f \
      -not -path './.git/*' -not -path './dist/*' \
      -not -path './local/apple/*' -not -path './local/vbios/*' \
      ! -name '.DS_Store' ! -name 'SHA256SUMS' -print0 \
    | sort -z | xargs -0 shasum -a 256 > SHA256SUMS )
  ok "SHA256SUMS written"
else
  bad "shasum not available"
fi

say
if [[ $FAIL -eq 0 ]]; then
  say "All checks passed."
else
  say "Some checks failed." >&2
  exit 1
fi

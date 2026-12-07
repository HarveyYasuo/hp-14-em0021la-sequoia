#!/bin/bash
#
# Automated checks. It applies and restores the LUT on the main display.
#
# Usage:
#   ./scripts/test.sh
#
# The state directory is temporary: your saved profiles are not touched.
#
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$ROOT/build"
CLI="$BUILD/amdcolorctl"
STATE_DIR="$(mktemp -d "${TMPDIR:-/tmp}/amdcolor-test.XXXXXX")"
export AMDCOLOR_STATE_DIR="$STATE_DIR"

cleanup() {
  if [[ -x "$CLI" ]]; then
    AMDCOLOR_STATE_DIR="$STATE_DIR" "$CLI" reset >/dev/null 2>&1 || true
  fi
  rm -rf "$STATE_DIR"
}
trap cleanup EXIT

"$ROOT/scripts/build.sh"

echo
echo "== 1. Autotest de hardware =="
"$CLI" selftest

echo
echo "== 2. Aplicar perfil Adrenalin =="
"$CLI" apply --profile adrenalin
"$CLI" status --json > "$STATE_DIR/status-applied.json"

python3 - "$STATE_DIR/status-applied.json" <<'PY'
import json, sys
s = json.load(open(sys.argv[1]))
def check(name, cond):
    print(("  OK   " if cond else "  FAIL ") + name)
    if not cond:
        raise SystemExit(1)
check("capacidad de LUT = 256", s["gammaCapacity"] == 256)
check("estado activo", s["enabled"] is True)
check("línea base guardada", s["baselinePresent"] is True)
check("saturación NO aplicada", s["saturationApplied"] is False)
check("matiz NO aplicado", s["hueApplied"] is False)
p = s["profile"]
check("perfil Adrenalin", p["name"] == "Adrenalin")
check("temperatura 7000 K", abs(p["temperature"] - 7000) < 0.01)
check("saturación guardada 140", abs(p["saturation"] - 140) < 0.01)
check("matiz guardado 0", abs(p["hue"]) < 0.01)
print("  status aplicado: OK")
PY

echo
echo "== 3. Perfil personalizado y desactivación =="
"$CLI" save-profile Prueba --temperature 5500 --brightness -10 --contrast 120
"$CLI" list-profiles --json > "$STATE_DIR/profiles-output.json"
python3 - "$STATE_DIR/profiles-output.json" <<'PY'
import json, sys
p = json.load(open(sys.argv[1]))
assert "Prueba" in p, "el perfil personalizado no se guardó"
assert abs(p["Prueba"]["temperature"] - 5500) < 0.01
print("  perfil personalizado guardado: OK")
PY

"$CLI" apply --profile Prueba --quiet
"$CLI" disable --quiet
"$CLI" status --json > "$STATE_DIR/status-disabled.json"
python3 - "$STATE_DIR/status-disabled.json" <<'PY'
import json, sys
s = json.load(open(sys.argv[1]))
assert s["enabled"] is False, "el estado sigue activo tras disable"
print("  desactivación: OK")
PY
"$CLI" delete-profile Prueba --quiet

echo
echo "== 4. Capturas de pantalla =="
screencapture -x -R 100,500,200,200 "$STATE_DIR/before.png"
"$CLI" apply --temperature 5000 --brightness -20 --contrast 130 --quiet
screencapture -x -R 100,500,200,200 "$STATE_DIR/after.png"
"$CLI" disable --quiet

H1="$(shasum -a 256 "$STATE_DIR/before.png" | awk '{print $1}')"
H2="$(shasum -a 256 "$STATE_DIR/after.png" | awk '{print $1}')"
echo "  before: $H1"
echo "  after:  $H2"
if [[ "$H1" == "$H2" ]]; then
  echo "  PASS capturas idénticas (la LUT no se captura)"
else
  echo "  WARN la región cambió entre capturas; repetir con contenido estático"
fi

echo
echo "== 5. Reaplicación de inicio de sesión =="
"$CLI" apply --profile adrenalin --quiet
"$CLI" login --quiet
"$CLI" status --json > "$STATE_DIR/status-login.json"
python3 - "$STATE_DIR/status-login.json" <<'PY'
import json, sys
s = json.load(open(sys.argv[1]))
assert s["enabled"] is True, "login no reaplicó el perfil"
assert s["profile"]["name"] == "Adrenalin"
print("  login: OK")
PY
"$CLI" disable --quiet

echo
echo "== 6. Reset =="
"$CLI" reset --quiet
"$CLI" status --json > "$STATE_DIR/status-reset.json"
python3 - "$STATE_DIR/status-reset.json" <<'PY'
import json, sys
s = json.load(open(sys.argv[1]))
assert s["enabled"] is False
assert s.get("profile") is None
assert s["baselinePresent"] is False
print("  reset: OK")
PY

echo
echo "Todas las pruebas automáticas terminaron."
echo "Falta la confirmación visual en Finder, Safari, vídeo y Roblox/Metal."

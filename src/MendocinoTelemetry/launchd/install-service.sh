#!/bin/sh
set -eu

mode=${1:---dry-run}
auto=${2:-}
if [ "$#" -gt 2 ] || { [ -n "$auto" ] && [ "$auto" != --enable-cppc-auto ]; } || { [ "$mode" != --dry-run ] && [ "$mode" != --apply ]; }; then
    echo "Uso: $0 [--dry-run|--apply] [--enable-cppc-auto]" >&2
    exit 2
fi
src=$(cd "$(dirname "$0")" && pwd -P)
label=com.hkvm.mendocino-telemetry
dest="/Library/PrivilegedHelperTools/$label"
plist="/Library/LaunchDaemons/$label.plist"

cd "$src"
expected="mendocino-monitor mendocino-telemetry mendocino-tctl-smc mendocino-pmctl $label.plist LICENSE.VirtualSMC install-service.sh"
for name in $expected; do
    [ -f "$name" ] && [ ! -L "$name" ] || { echo "Falta el archivo regular $name" >&2; exit 1; }
done
/usr/bin/shasum -a 256 $expected | /usr/bin/diff - SHA256-v942.txt
/usr/bin/plutil -lint "$label.plist"
[ "$(/usr/bin/plutil -extract Label raw -o - "$label.plist")" = "$label" ]
[ "$(/usr/bin/plutil -extract ProgramArguments.0 raw -o - "$label.plist")" = "$dest/mendocino-monitor" ]
[ "$(/usr/bin/plutil -extract ProgramArguments.1 raw -o - "$label.plist")" = --service ]
[ ! -L "$dest" ] && [ ! -L "$plist" ] || { echo "Ruta de destino inesperada" >&2; exit 1; }

if [ "$mode" = --dry-run ]; then
    printf 'DRY-RUN OK. Binarios en %s, servicio de sistema en %s.\n' "$dest" "$plist"
    exit 0
fi

/usr/bin/sudo -v
# Do not replace binaries while an earlier instance is running as root.
if /usr/bin/sudo /bin/launchctl print "system/$label" >/dev/null 2>&1; then
    echo "Descarga primero el servicio existente con: sudo launchctl bootout system/$label" >&2
    exit 1
fi
# Refuse a writable/untrusted helper parent or symlink targets.
[ "$(/usr/bin/stat -f '%u' /Library/PrivilegedHelperTools)" = 0 ] || exit 1
[ "$(/usr/bin/find /Library/PrivilegedHelperTools -maxdepth 0 -perm +022 -print)" = "" ] || exit 1
if [ -e "$dest" ]; then
    [ "$(/usr/bin/stat -f '%u' "$dest")" = 0 ] || exit 1
    [ "$(/usr/bin/find "$dest" -maxdepth 0 -perm +022 -print)" = "" ] || exit 1
fi
for name in mendocino-monitor mendocino-telemetry mendocino-tctl-smc mendocino-pmctl enable-cppc-auto; do
    [ ! -L "$dest/$name" ] || { echo "Destino symlink rechazado: $name" >&2; exit 1; }
done
/usr/bin/sudo /usr/bin/install -d -o root -g wheel -m 755 "$dest"
/usr/bin/sudo /usr/bin/install -o root -g wheel -m 755 \
    mendocino-monitor mendocino-telemetry mendocino-tctl-smc mendocino-pmctl "$dest/"
/usr/bin/sudo /usr/bin/install -o root -g wheel -m 644 LICENSE.VirtualSMC "$dest/"
/usr/bin/sudo /usr/bin/install -o root -g wheel -m 644 "$label.plist" "$plist"
for name in mendocino-monitor mendocino-telemetry mendocino-tctl-smc mendocino-pmctl LICENSE.VirtualSMC; do
    /usr/bin/cmp -s "$name" "$dest/$name"
done
/usr/bin/cmp -s "$label.plist" "$plist"
if [ "$auto" = --enable-cppc-auto ]; then
    /usr/bin/sudo /usr/bin/install -o root -g wheel -m 644 /dev/null "$dest/enable-cppc-auto"
fi
/usr/bin/sudo /bin/launchctl enable "system/$label"
/usr/bin/sudo /bin/launchctl bootstrap system "$plist"

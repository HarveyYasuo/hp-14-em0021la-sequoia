#!/bin/sh
set -eu

src=$(cd "$(dirname "$0")/.." && pwd)
if [ "$#" -ne 1 ]; then
    echo "Uso: $0 DIRECTORIO_DE_SALIDA" >&2
    exit 2
fi
mkdir -p "$1"
out=$(cd "$1" && pwd)
xcrun swiftc -O -warnings-as-errors -import-objc-header "$src/monitor/PowerMessages.h" \
    "$src/monitor/mendocino-monitor.swift" "$src/monitor/TelemetryService.swift" \
    -o "$out/mendocino-monitor"
for tool in mendocino-telemetry mendocino-tctl-smc; do
    xcrun clang -std=c11 -O2 -Wall -Wextra -Werror "$src/cli/$tool.c" \
        -framework IOKit -framework CoreFoundation -o "$out/$tool"
done
cp "$src/launchd/com.hkvm.mendocino-telemetry.plist" "$src/launchd/install-service.sh" \
    "$src/cli/LICENSE.VirtualSMC" "$out/"
plutil -lint "$out/com.hkvm.mendocino-telemetry.plist"
(cd "$out" && shasum -a 256 mendocino-monitor mendocino-telemetry mendocino-tctl-smc \
    com.hkvm.mendocino-telemetry.plist LICENSE.VirtualSMC install-service.sh > SHA256-v900.txt)

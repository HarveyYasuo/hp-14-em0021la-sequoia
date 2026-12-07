# Historial

## 2026-12-06 · Primera publicación limpia

- EFI base **v98.6** (RembrandtGfx `d30bbe1c…14ca`) con **Bluetooth A4.1**.
- macOS objetivo: **Sequoia 15.8.3 (24H241)**; OpenCore **1.0.8** (DEBUG).
- SMBIOS `iMacPro1,1` con marcadores `CHANGE-ME-*`; sin seriales reales.
- Eliminados del árbol público:
  - `IO80211FamilyLegacy.kext` y `IOSkywalkFamily.kext` (Apple).
  - `ATY,bin_image` (VBIOS AMD/OEM).
  - `XHCITrace.kext` (diagnóstico sin fuente publicada).
- Añadidos scripts para obtener esas piezas localmente:
  - `scripts/download-macos.sh`
  - `scripts/extract-apple-kexts.sh`
  - `scripts/prepare-vbios.sh`
  - `scripts/assemble-efi.sh`
  - `scripts/set-smbios.sh`
  - `scripts/install-to-esp.sh`
  - `scripts/verify.sh`
- `ocvalidate` 1.0.8 sin incidencias en la plantilla y en la EFI ensamblada.
- `Misc/Debug/Target=3`: se conserva el log por consola, sin escribir en la ESP.
- Fuente incluida: RembrandtGfx v98.6, MendocinoPowerManagement 0.4.2,
  MendocinoTelemetry 0.1.1, SSDT `.dsl` del HP.

### Verificado físicamente en este equipo

- Arranque y escritorio, Metal operativo.
- Audio interno (AppleALC layout 55).
- Teclado, touchpad, batería, NVMe, Ethernet.
- Wi-Fi RTL8852BE (5 GHz) con el stack legacy.
- Bluetooth A4.1: `State: On`, `THIRD_PARTY_DONGLE`, firmware `v64888 c4732`,
  LMP 5.2, On/Off y detección BLE.
- Roblox 90 s: GPU 19–46 %, VRAM pico 473 MiB, 0 reinicios.

### Limitaciones conocidas

- Suspensión S3/S0ix no implementada.
- Firefox WebRender puede provocar `gpuRestart` (ruta GL, P0 abierto).
- Cámara sin captura acreditada; audio HDMI/DP no implementado.
- El panel es de 59,983 Hz: 60 FPS visibles como máximo.
- El Wi-Fi necesita dos kexts Apple que el usuario debe aportar.
- El panel interno necesita el VBIOS generado localmente.

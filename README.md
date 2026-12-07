# HP 14-em0021la · macOS Sequoia

EFI y documentación para reinstalar **macOS Sequoia 15.8.3 (24H241)** en el
**HP 14-em0021la** (AMD Ryzen 5 7520U, Mendocino) con **OpenCore 1.0.8**.

Estado: **EFI v98.6 + Bluetooth A4.1, verificada físicamente** en este equipo.
El repositorio no contiene macOS, kexts de Apple, el VBIOS OEM ni datos
personales. Los scripts los obtienen de tu propio equipo o de Apple.

> Este port no es un Mac. Suspensión, cámara, audio HDMI y algunas rutas
> gráficas siguen sin resolverse. Lee [COMPATIBILITY.md](COMPATIBILITY.md)
> antes de usarlo como equipo principal.

---

## Hardware validado

| Pieza | Modelo |
| --- | --- |
| Portátil | HP 14-em0021la |
| CPU | AMD Ryzen 5 7520U (Family 17h, modelo A0h, 4C/8T) |
| iGPU | Radeon 610M, `1002:1506` (Mendocino, RDNA2, 2 CU) |
| RAM | 16 GB LPDDR5-5500 (2 × 8 GB Hynix) |
| Almacenamiento | SK hynix BC901 512 GB NVMe |
| Pantalla | 1920×1080, 59,983 Hz |
| Wi-Fi | Realtek RTL8852BE `10ec:b85b` |
| Bluetooth | Realtek RTL8852BE BT `0bda:b85d` |
| Ethernet | Realtek RTL8153 (USB, `1000baseT`) |
| Audio | AMD HDA `1022:15e3`, codec Realtek `10ec:0236` |
| Touchpad | ELAN07B8 (I2C HID) |
| Cámara | HP True Vision `05c8:0445` |

## Qué funciona hoy

| Área | Estado |
| --- | --- |
| Arranque OpenCore / macOS | **Funcional** |
| GPU / Metal | **Funcional** (identidad RX 6600, 512 MB de carve-out UMA + 6 GB GART) |
| Vídeo interno | **Funcional** (GOP + RembrandtGfx) |
| Audio interno | **Funcional** (AppleALC, layout 55) |
| Teclado y touchpad | **Funcional** (VoodooPS2, VoodooI2C) |
| Batería y carga | **Funcional** (SMCBatteryManager) |
| Ethernet | **Funcional** (RTL8153, 1000baseT) |
| Wi-Fi | **Funcional** con el stack legacy (requiere kexts Apple locales) |
| Bluetooth | **Funcional** (A4.1: On, dongle, BLE; falta enlace HID/audio real) |
| Reposo CPU C1/C2 | **Funcional** (MendocinoPowerManagement) |
| Apagado / reinicio | **Funcional** (con historial de `shutdown_stall`) |
| Suspensión S3/S0ix | **No implementada** |
| Cámara | **No funcional / sin captura acreditada** |
| Audio HDMI/DP | **No implementado** |
| Firefox WebRender | **Inestable**: resets de GPU en la ruta GL (`0x400004000`) |

Detalle, evidencias y límites: [COMPATIBILITY.md](COMPATIBILITY.md).

## Inicio rápido

Requisitos: un Mac (o el propio Hackintosh) para preparar el USB, un USB de
16 GB o más, y una copia de seguridad.

```bash
git clone https://github.com/HarveyYasuo/hp-14-em0021la-sequoia.git
cd hp-14-em0021la-sequoia

# 1. Descarga macOS desde Apple (no se aloja en el repo)
./scripts/download-macos.sh

# 2. Genera el VBIOS desde tu propio firmware (obligatorio para el panel interno)
./scripts/prepare-vbios.sh VFCT.bin
#    o, si conservas una EFI funcional:
# ./scripts/prepare-vbios.sh --from-plist /ruta/a/config.plist

# 3. (Opcional) Wi-Fi: copia los dos kexts Apple desde un donante que poseas
./scripts/extract-apple-kexts.sh --from /ruta/al/donante

# 4. Ensambla y valida
./scripts/assemble-efi.sh --with-wifi     # sin Wi-Fi: omite --with-wifi y el paso 3

# 5. Pon tu SMBIOS (GenSMBIOS, iMacPro1,1). No compartas estos valores.
./scripts/set-smbios.sh --config dist/EFI/OC/config.plist SERIAL MLB UUID ROM

# 6. Copia a la ESP del USB
./scripts/install-to-esp.sh --esp /Volumes/EFI --source dist/EFI
```

Guía completa, BIOS, USB y primer arranque: [INSTALL.md](INSTALL.md).

## Qué NO está en el repositorio

| Elemento | Motivo | Cómo obtenerlo |
| --- | --- | --- |
| Instalador de macOS | Copyright de Apple | `scripts/download-macos.sh` |
| `IO80211FamilyLegacy.kext`, `IOSkywalkFamily.kext` | Binarios de Apple | `scripts/extract-apple-kexts.sh` desde un donante tuyo |
| `ATY,bin_image` (VBIOS Mendocino) | Firmware AMD/OEM | `scripts/prepare-vbios.sh` desde tu `VFCT` o una EFI propia |
| Serial, MLB, UUID, ROM | Identificadores personales | GenSMBIOS + `scripts/set-smbios.sh` |
| Volcados ACPI OEM, firmware, VBIOS | No redistribuibles | Se extraen localmente si hacen falta |

El detalle legal y de procedencia está en [PROVENANCE.md](PROVENANCE.md).

## Estructura

```
EFI/                 Plantilla OpenCore (sin Apple kexts ni VBIOS)
  BOOT/BOOTx64.efi
  OC/OpenCore.efi
  OC/ACPI/           SSDTs compilados
  OC/Drivers/        OpenRuntime, OpenHfsPlus
  OC/Kexts/          Kexts de terceros y propios
  OC/config.plist    Plantilla saneada
acpi/                Fuentes .dsl de los SSDTs
src/                 Fuente de RembrandtGfx (v98.6), MendocinoPowerManagement y MendocinoTelemetry
scripts/             Descarga, extracción, ensamblado, SMBIOS, instalación y validación
docs/                Arquitectura, GPU, Bluetooth, Wi-Fi, energía, recuperación
LICENSES/            Textos de licencia de terceros
tools/ocvalidate     Validador de OpenCore 1.0.8
```

`dist/` y `local/` se generan en tu máquina y están ignorados por git.

## Validación

- `ocvalidate` 1.0.8: **sin incidencias** en la plantilla y en la EFI ensamblada.
- 90 s de Roblox: GPU 19–46 % (media 28 %), VRAM pico 473 MiB de ~506 MiB,
  CPU del juego ~122 %, **0 reinicios de GPU**.
- Bluetooth A4.1: `State: On`, `THIRD_PARTY_DONGLE`, firmware `v64888 c4732`,
  LMP 5.2, On/Off y detección BLE verificados.
- Panel interno: 59,983 Hz. Los 60 FPS de Roblox son el límite del panel, no de
  la GPU. Ver [docs/GPU.md](docs/GPU.md).

## Créditos y licencia

La base del driver gráfico es de **RLuf** y **caoshiyuan0211-blip**; el resto
es integración y pruebas de **HarveyYasuo**, sobre kexts de Acidanthera,
VoodooI2C, FranciumOS y otros. Ver [CREDITS.md](CREDITS.md) y
[THIRD-PARTY.md](THIRD-PARTY.md).

El trabajo propio y la integración se publican bajo **GPL-2.0**. Cada
componente de terceros conserva su licencia en `LICENSES/`.

macOS es una marca de Apple Inc. Este proyecto no está afiliado a Apple.

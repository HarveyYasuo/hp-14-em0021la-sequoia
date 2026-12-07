# Créditos

Este proyecto existe gracias a trabajo ajeno. La autoría se separa así:

## Base del driver gráfico

- **RLuf** — [`hackintosh-radeon-610m-sequoia`](https://github.com/RLuf/hackintosh-radeon-610m-sequoia),
  GPL-2.0. Es la base directa de `RembrandtGfx` y de los scripts de VFCT/ATOM.
- **caoshiyuan0211-blip** — [`winmax2-2022-6800u-hackintosh`](https://github.com/caoshiyuan0211-blip/winmax2-2022-6800u-hackintosh).
  Origen del port original para Radeon 680M/610M (Rembrandt/Mendocino).

`RembrandtGfx` en este repositorio es una instantánea del árbol v98.6 con los
parches de integración de HarveyYasuo. El binario publicado en la EFI
(SHA-256 `d30bbe1c0f30934c9cdbbc221ca64b2efcbd6e24ae7085ea9e545260f5ee14ca`)
corresponde a esa instantánea.

## Integración y pruebas (trabajo propio)

**HarveyYasuo**:

- Integración de ACPI (SSDT-CPUR, EC/USBX, RTC0) para el HP 14-em0021la.
- Audio interno (selección de layout 55 con AppleALC).
- Wi-Fi RTL8852BE con el stack legacy y Ethernet RTL8153.
- Bluetooth RTL8852BE (A4/A4.1): kexts, NVRAM y verificación física.
- Batería, C1/C2, CPPC/EPP, telemetría Tctl y herramientas de diagnóstico.
- Configuración OpenCore, saneado, scripts, documentación y pruebas de
  estabilidad (Roblox, Metal, USB, energía).

## Componentes de terceros

| Proyecto | Uso |
| --- | --- |
| [Acidanthera/OpenCorePkg](https://github.com/acidanthera/OpenCorePkg) | OpenCore 1.0.8, OpenRuntime, OpenHfsPlus |
| [Acidanthera/Lilu](https://github.com/acidanthera/Lilu) | Infraestructura de kexts |
| [Acidanthera/VirtualSMC](https://github.com/acidanthera/VirtualSMC) | SMC emulado y SMCBatteryManager |
| [Acidanthera/AppleALC](https://github.com/acidanthera/AppleALC) | Audio interno |
| [Acidanthera/NVMeFix](https://github.com/acidanthera/NVMeFix) | NVMe |
| [Acidanthera/VoodooPS2](https://github.com/acidanthera/VoodooPS2) | Teclado PS/2 |
| [Acidanthera/BrcmPatchRAM](https://github.com/acidanthera/BrcmPatchRAM) | BlueToolFixup |
| [VoodooI2C/VoodooI2C](https://github.com/VoodooI2C/VoodooI2C) | Touchpad I2C |
| [FranciumOS-org/AirPort_RTW89](https://github.com/FranciumOS-org/AirPort_RTW89) | Wi-Fi RTL8852BE |
| [thegwchr/RealtekBluetoothFirmware](https://github.com/thegwchr) | Firmware Bluetooth Realtek |
| [dhinakg/AMFIPass](https://github.com/dhinakg) | Excepción AMFI para el stack Wi-Fi legacy |
| [USBToolBox](https://github.com/USBToolBox/kext) | Mapa USB |
| [1Revenger1/ECEnabler](https://github.com/1Revenger1/ECEnabler) | Lectura de EC |
| [Dortania/OpenCore-Legacy-Patcher](https://github.com/dortania/OpenCore-Legacy-Patcher) | Origen del override ECM del RTL8153 |
| [corpnewt/GenSMBIOS](https://github.com/corpnewt/GenSMBIOS) | Generación de SMBIOS |

Las licencias completas están en [`LICENSES/`](LICENSES/) y el mapa por kext en
[THIRD-PARTY.md](THIRD-PARTY.md).

## Reconocimientos

- A la comunidad Hackintosh por la documentación y las herramientas.
- A los autores de los kexts, sin cuyo trabajo este port no arrancaría.
- A Apple, por macOS. Este proyecto no está afiliado a Apple.

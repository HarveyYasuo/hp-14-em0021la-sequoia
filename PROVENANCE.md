# Procedencia y política de publicación

Este repositorio es una **publicación de integración**, no una copia de un
sistema instalado. Se ha construido desde la EFI funcional `cfg-v986-BT-A4.1`
del autor, eliminando todo lo que no se puede redistribuir.

## Qué es original de este repositorio

- La configuración de OpenCore para el HP 14-em0021la, saneada.
- Los SSDT de ACPI y sus fuentes `.dsl` (`acpi/`).
- `MendocinoPowerManagement` y `MendocinoTelemetry` (fuente y binarios).
- Los scripts de descarga, extracción, ensamblado, SMBIOS y validación.
- La documentación y las pruebas descritas en [COMPATIBILITY.md](COMPATIBILITY.md).

## Qué es derivado

- `src/RembrandtGfx` es una instantánea del árbol **v98.6** del port de
  **RLuf** (GPL-2.0), a su vez derivado del trabajo de **caoshiyuan0211-blip**.
  Se incluye la fuente para cumplir la GPL. El binario de la EFI
  (`d30bbe1c…14ca`) corresponde a esa instantánea.
- El resto de kexts son releases oficiales de sus autores, sin modificar salvo
  donde se indique. Ver [THIRD-PARTY.md](THIRD-PARTY.md).

## Qué se excluye deliberadamente

| Excluido | Motivo | Sustituto |
| --- | --- | --- |
| Instalador/recovery de macOS | Copyright de Apple | `scripts/download-macos.sh` |
| `IO80211FamilyLegacy.kext`, `IOSkywalkFamily.kext` | Binarios de Apple | `scripts/extract-apple-kexts.sh` (donante propio) |
| `ATY,bin_image` (VBIOS Mendocino) | Firmware AMD/OEM | `scripts/prepare-vbios.sh` |
| Serial, MLB, SystemUUID, ROM | Identificadores personales | GenSMBIOS + `scripts/set-smbios.sh` |
| Volcados ACPI OEM, BIOS, firmware PSP/SMU/VCN | No redistribuibles | Se extraen localmente si hacen falta |
| Registros con MAC, UUID de disco o rutas privadas | Datos personales | Extractos saneados |
| `Extra`/artefactos de otros equipos | Licencia/procedencia incierta | No se publican |

## Sobre el VBIOS

`ATY,bin_image` es la VBIOS genérica de Mendocino (`102-MENDOCINO-006`,
46 592 bytes con las tablas ATOM aumentadas). Su titularidad es de AMD. Por eso
el repositorio **no** la contiene. El script la reconstruye desde el `VFCT` del
propio portátil o la recupera de una EFI que el usuario ya posea.

Con el firmware de este modelo, la reconstrucción produce:

```
SHA-256 a9569698fd626ae53953ebfd40b7395f9dafd341ded5ccde5478401e87e65e0f
```

Ese hash es una huella, no el binario.

## Sobre los kexts de Apple

El Wi-Fi RTL8852BE usa el stack legacy de Apple: `IOSkywalkFamily` (paquete
1.2.0) y `IO80211FamilyLegacy` (1.0.0), más `AMFIPass`. Son binarios de Apple y
no se distribuyen. El usuario debe obtenerlos de un macOS/EFI que posea. Sin
ellos, Ethernet y Bluetooth siguen funcionando.

## Sobre macOS

macOS es software de Apple. Este repositorio no contiene el sistema, ni el
instalador, ni claves, ni cuentas. La instalación requiere una copia obtenida
legalmente de Apple. El proyecto no fomenta el uso de macOS fuera de su
licencia; el usuario es responsable de cumplirla.

## Marcas

Apple, macOS, Mac y Metal son marcas de Apple Inc. AMD, Radeon y Ryzen son
marcas de Advanced Micro Devices, Inc. Los demás nombres pertenecen a sus
respectivos titulares. Este proyecto no está afiliado a ninguno de ellos.

## Correcciones

Si eres titular de derechos y crees que algún archivo no debería estar aquí,
abre un issue o contacta al autor para retirarlo.

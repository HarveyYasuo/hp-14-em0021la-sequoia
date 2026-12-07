# Instalación

Guía para reinstalar macOS Sequoia 15.8.3 (24H241) en el HP 14-em0021la desde
cero. La EFI validada es la de este repositorio **después** de ejecutar
`scripts/assemble-efi.sh`.

> Probado en este modelo concreto. No es una guía genérica de Hackintosh.
> Guarda el USB y una copia de la EFI que funcione antes de tocar la ESP.

---

## 0. Antes de empezar

Necesitas:

- El portátil HP 14-em0021la (Ryzen 5 7520U).
- Un Mac o el propio Hackintosh para preparar el USB.
- Un USB de 16 GB o más (se borrará).
- Copia de seguridad de tus datos. El instalador puede borrar el disco.
- Otro equipo o un USB de recuperación para volver atrás si algo falla.

No necesitas Linux para el uso normal. Solo hace falta un Linux live (o una
copia del `VFCT`) **una vez** si el VBIOS no lo tienes ya en una EFI de
respaldo.

## 1. BIOS / UEFI

La unidad validada arranca OpenCore desde la ESP con el firmware de HP. Ajusta
lo siguiente si tu firmware lo permite (los nombres cambian según la versión):

| Ajuste | Valor recomendado | Nota |
| --- | --- | --- |
| Secure Boot | **Desactivado** | OpenCore no está firmado con claves de Microsoft/Apple. |
| Fast Boot | **Desactivado** | Evita que el firmware se salte el USB. |
| CSM / Legacy | **Desactivado** (solo UEFI) | La EFI es x86_64 UEFI. |
| TPM | Indiferente / desactivado si da problemas | No se usa. |
| SVM | Opcional | Solo si quieres virtualización. |
| Arranque | USB primero | Cámbialo al terminar. |

No se ha modificado ni flasheado el firmware. No se requiere undervolt,
desbloqueo ni menús ocultos.

## 2. Descargar macOS desde Apple

En un Mac:

```bash
./scripts/download-macos.sh
```

Descarga `Install macOS Sequoia.app` con `softwareupdate`. También puedes
descargarlo manualmente desde la Mac App Store. El repositorio **no** aloja el
instalador.

## 3. Crear el USB

### Opción A — instalador completo (recomendado)

```bash
diskutil list
# Identifica el USB, por ejemplo /dev/disk4
sudo /Applications/Install\ macOS\ Sequoia.app/Contents/Resources/createinstallmedia \
  --volume /Volumes/MyUSB --nointeraction
```

Cuando termine, el USB se llama `Install macOS Sequoia`.

### Opción B — recovery de OpenCore

Solo si no puedes descargar el instalador completo. Usa `macrecovery.py` de
OpenCorePkg para obtener `BaseSystem.img` y `com.apple.recovery.boot`, y
colócalos en la raíz del USB. La instalación necesitará red.

## 4. Preparar la EFI

### 4.1 Clonar

```bash
git clone https://github.com/HarveyYasuo/hp-14-em0021la-sequoia.git
cd hp-14-em0021la-sequoia
```

### 4.2 VBIOS (obligatorio para el panel interno)

El driver gráfico necesita `ATY,bin_image`, que es firmware AMD y no se
distribuye aquí. Tienes tres caminos:

**A. Desde una EFI que ya funcione** (lo más fácil si conservas una copia):

```bash
./scripts/prepare-vbios.sh --from-plist /ruta/a/EFI/OC/config.plist
```

**B. Desde el `VFCT` de tu propio portátil** (Linux live, sin instalar nada):

```bash
# En Linux:
sudo cp /sys/firmware/acpi/tables/VFCT /media/USB/VFCT.bin
# De vuelta en macOS:
./scripts/prepare-vbios.sh VFCT.bin
```

El script extrae la imagen `1002:1506`, la parchea a `1002:73ff` y añade las
tablas ATOM que espera el framebuffer de Apple. Con el firmware de este modelo
el SHA-256 resultante es
`a9569698fd626ae53953ebfd40b7395f9dafd341ded5ccde5478401e87e65e0f`.

**C. Desde una ROM que ya tengas**:

```bash
./scripts/prepare-vbios.sh --from-rom /ruta/610m-73ff-aug.rom
```

Sin VBIOS puedes ensamblar con `--no-vbios`, pero es probable que el panel se
quede negro al entrar macOS. Úsalo solo para diagnóstico.

### 4.3 Wi-Fi (opcional)

El Wi-Fi RTL8852BE necesita dos kexts de Apple (`IOSkywalkFamily` legacy y
`IO80211FamilyLegacy`) que no se pueden redistribuir. Si los tienes en una EFI
funcional o en un donante que poseas:

```bash
./scripts/extract-apple-kexts.sh --from /ruta/a/EFI/OC/Kexts
```

Si no los tienes, omite este paso. **Ethernet y Bluetooth funcionan sin ellos.**
No actives `AirPort_RTW89` ni el `Block` de `IOSkywalkFamily` a mano si faltan
los kexts.

### 4.4 Ensamblar y validar

```bash
./scripts/assemble-efi.sh --with-wifi     # o sin --with-wifi
```

El resultado queda en `dist/EFI` y pasa `ocvalidate` 1.0.8.

### 4.5 SMBIOS

El repositorio trae marcadores `CHANGE-ME-*`. Genera un SMBIOS **iMacPro1,1**
con [GenSMBIOS](https://github.com/corpnewt/GenSMBIOS) y escribe los valores:

```bash
./scripts/set-smbios.sh --config dist/EFI/OC/config.plist \
  SERIAL MLB UUID ROM_HEX
```

- No uses un serial de otra persona.
- No subas estos valores a git. `dist/` está ignorado.
- Sin un SMBIOS propio, macOS puede arrancar, pero iCloud/App Store no serán
  fiables.

## 5. Copiar la EFI al USB

```bash
diskutil list
sudo diskutil mount diskXs1        # la partición EFI del USB
./scripts/install-to-esp.sh --esp /Volumes/EFI --source dist/EFI
```

El script renombra la EFI anterior antes de copiar. También puedes copiar
`dist/EFI` a mano a la raíz de la partición EFI.

## 6. Primer arranque

1. Conecta el USB y enciende con `F9` (menú de arranque de HP) o el atajo de
   tu firmware.
2. Elige el USB UEFI.
3. En OpenCore elige **Install macOS Sequoia**.
4. Si arranca a una pantalla negra, revisa la sección de VBIOS y prueba `-v`.
5. Instala macOS. El equipo se reiniciará varias veces; vuelve a elegir el USB
   y luego el disco interno.
6. Al terminar, monta la ESP del disco interno y copia ahí `dist/EFI`.
7. Cambia el orden de arranque en la BIOS o deja OpenCore como primera opción.

## 7. Primeras comprobaciones

```bash
sw_vers                       # 15.8.3 / 24H241
system_profiler SPDisplaysDataType | head -20
system_profiler SPBluetoothDataType | head -20
kmutil showloaded | grep -Ei 'RembrandtGfx|VirtualSMC|Voodoo|AirPort'
```

Esperado:

- GPU `AMD Radeon RX 6600` con Metal (identidad simulada; el silicio es 610M).
- Bluetooth `State: On`, `Chipset: THIRD_PARTY_DONGLE` (si el dongle interno
  está presente y los kexts cargaron).
- Wi-Fi solo si añadiste los dos kexts Apple.

## 8. Recuperación

- Conserva el USB de instalación y una copia de la EFI anterior.
- `install-to-esp.sh` deja `EFI.backup-YYYYmmdd-HHMMSS` en la ESP.
- Para arrancar en modo seguro añade `-x` a `boot-args`; para diagnóstico,
  `-v keepsyms=1 debug=0x100`.
- Si el panel se queda negro tras actualizar, vuelve a la EFI de respaldo
  antes de cambiar ACPI o NVRAM.
- No borres la NVRAM a ciegas: contiene la configuración de Bluetooth y de
  arranque.

Más detalle: [docs/RECOVERY.md](docs/RECOVERY.md).

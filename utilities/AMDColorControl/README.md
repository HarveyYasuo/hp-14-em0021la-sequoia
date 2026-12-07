# AMD Color Control

Utilidad de espacio de usuario para ajustar la reproducción de color del
panel interno eDP de la Radeon 610M (Mendocino) en macOS Sequoia, usando la
LUT gamma pública de CoreGraphics.

- App nativa SwiftUI + CLI.
- Perfiles, persistencia y reaplicación al iniciar sesión.
- Sin kext, sin MMIO, sin root, sin cambios en OpenCore, VBIOS, SMBIOS, SIP ni
  la aceleración Metal.

Informe técnico completo: [`../../docs/COLOR-CONTROL.md`](../../docs/COLOR-CONTROL.md).

---

## Qué aplica y qué no

| Control | Rango | Estado |
| --- | --- | --- |
| Temperatura | 4000–10000 K (neutro 6500) | **Se aplica** |
| Brillo digital | −100…100 (neutro 0) | **Se aplica** |
| Contraste | 0…200 (neutro 100) | **Se aplica** |
| Gamma | 0,5…2,5 (neutro 1,0) | **Se aplica** |
| Saturación | 0…200 | **Se guarda, no se aplica** |
| Matiz | −180…180 | **Se guarda, no se aplica** |

La LUT es 1D por canal. No puede mezclar R/G/B, así que la saturación, el
matiz, «Juegos vívidos» y la corrección de daltonismo **no están
implementados**. No se simulan: la app los muestra deshabilitados y el CLI
informa `saturationApplied: false` y `hueApplied: false`.

La LUT se aplica después del compositor y del CSC del *display pipe*. Afecta a
toda la salida física del panel, incluidas apps Metal. `screencapture` no
captura la LUT y, en este equipo, tampoco capturó el contenido de las ventanas
(solo fondo y barra de menús). Por eso las capturas **no** son una prueba
válida del contenido: la verificación es visual.

### Fase 2 (CSC)

La investigación de la matriz CSC está cerrada sin implementación:

- Mendocino es DCN 3.1.6 y los registros `MPC_OUT0_CSC_*` coinciden con 3.1.2.
- Apple tiene una ruta interna de color matrix, pero
  `IOAccelDisplayPipeUserClient2::setPipeIndex` exige el entitlement privado
  `com.apple.private.hid.client.event-monitor` y acceso exclusivo al pipe.
- En esta máquina el intento devuelve `0xe00002c5`
  (`kIOReturnExclusiveAccess`).
- No hay API pública ni SPI de CoreGraphics/SkyLight para una matriz de
  display.
- La única vía restante es un cambio en RembrandtGfx con MMIO validado; no se
  ha hecho.

Informe completo:
[`../../docs/COLOR-CONTROL-PHASE2.md`](../../docs/COLOR-CONTROL-PHASE2.md).

---

## Requisitos

- macOS 13 o superior (probado en Sequoia 15.8.3).
- Command Line Tools (`swiftc`, `xcrun`, `codesign`). No hace falta Xcode.
- Panel interno como display principal (`CGMainDisplayID()`).
- Una sesión gráfica del usuario. No hace falta sudo.

---

## Compilar

```bash
cd utilities/AMDColorControl
./scripts/build.sh
```

Genera:

```text
build/amdcolorctl
build/AMDColorControl.app
```

El `.app` se firma ad-hoc. Si Gatekeeper lo bloquea en otra máquina, ábrelo
con clic derecho → Abrir, o compílalo localmente.

---

## Instalar

```bash
./scripts/install.sh
```

Copia:

| Elemento | Ruta |
| --- | --- |
| App | `~/Applications/AMDColorControl.app` |
| CLI | `~/Library/Application Support/AMDColorControl/bin/amdcolorctl` |
| LaunchAgent | `~/Library/LaunchAgents/com.harvey.amdcolorcontrol.plist` |
| Estado/perfiles | `~/Library/Application Support/AMDColorControl/` |

El `LaunchAgent` ejecuta `amdcolorctl login --quiet` al iniciar sesión y
reaplica el último perfil activo. Sin `--no-agent` no se instala el agente.

---

## Desinstalar

```bash
./scripts/uninstall.sh
```

Restaura la tabla original, descarga el agente y borra app, CLI y estado. Con
`--keep-config` conserva los perfiles.

---

## Uso del CLI

```bash
CLI="$HOME/Library/Application Support/AMDColorControl/bin/amdcolorctl"

# Estado
"$CLI" status
"$CLI" status --json

# Perfil Adrenalin (7000 K; saturación 140 guardada, no aplicada)
"$CLI" apply --profile adrenalin

# Ajustes sueltos
"$CLI" apply --temperature 7000 --brightness 0 --contrast 100 --gamma 1.0

# Perfil personalizado
"$CLI" save-profile Cine --temperature 5500 --contrast 115
"$CLI" apply --profile Cine
"$CLI" list-profiles
"$CLI" delete-profile Cine

# Activar / desactivar / restaurar
"$CLI" enable
"$CLI" disable
"$CLI" reset

# Prueba de hardware (aplica y restaura una tabla de prueba)
"$CLI" selftest
```

`disable` escribe la línea base guardada. `reset` llama a
`CGDisplayRestoreColorSyncSettings()` y limpia el estado.

---

## App

Abre `~/Applications/AMDColorControl.app`.

- Interruptor **Activar ajustes de color**.
- Deslizadores de temperatura, brillo, contraste y gamma.
- Sección **Guardado en el perfil, no aplicado** para saturación y matiz.
- **Aplicar ahora**, **Desactivar**, **Restablecer color**.
- Perfiles integrados **Neutral** y **Adrenalin**; guardar/cargar perfiles
  personalizados.
- Reaplica el perfil cuando cambia la configuración de pantalla o el equipo
  despierta.

El perfil Adrenalin usa los valores de referencia:

```text
Temperatura 7000 K · Brillo 0 · Contraste 100
Saturación 140 (guardada, no aplicada) · Matiz 0 (guardado, no aplicado)
```

---

## Persistencia

```text
~/Library/Application Support/AMDColorControl/state.json
~/Library/Application Support/AMDColorControl/profiles.json
```

`state.json` contiene el perfil activo, la línea base original de la LUT y la
última tabla aplicada. La línea base se guarda **antes** de escribir, para
poder restaurar aunque la app se cierre o falle.

Puedes usar otro directorio para pruebas:

```bash
AMDCOLOR_STATE_DIR=/tmp/amdcolor-test ./build/amdcolorctl status
```

---

## Pruebas

Automáticas:

```bash
./scripts/test.sh
```

Comprueba:

1. `CGDisplayGammaTableCapacity == 256`.
2. Lectura de la tabla.
3. Escritura, cambio visible en la lectura y restauración exacta.
4. Perfil Adrenalin aplicado; saturación/matiz reportados como no aplicados.
5. Perfil personalizado guardado, aplicado y borrado.
6. `disable` deja el estado inactivo.
7. Capturas antes/después (aviso si el contenido cambió).
8. `reset` limpia estado y línea base.

Físicas (obligatorias, con el usuario delante):

- [ ] Finder/escritorio: el tono cambia al activar 7000 K y vuelve al
      desactivar.
- [ ] Safari: texto, imágenes y vídeo cambian.
- [ ] Reproductor de vídeo local.
- [ ] Roblox/Metal: el juego cambia, sin tirones ni `gpuRestart`.
- [ ] Capturas: siguen saliendo sin el tinte (comportamiento esperado).
- [ ] Cambio de resolución: el perfil se reaplica.
- [ ] Reinicio: el `LaunchAgent` reaplica el perfil.
- [ ] `reset` deja el color original.
- [ ] Metal y Roblox siguen estables.

No se afirma cobertura global hasta completar estas pruebas.

---

## Seguridad y recuperación

- La API valida el tamaño y el rango `[0,1]`; una tabla inválida devuelve
  `kCGErrorRangeCheck` y no se escribe.
- La línea base se guarda en disco antes de aplicar.
- `Desactivar` restaura la línea base; `Restablecer color` usa ColorSync.
- Si el panel queda con un tono raro, ejecuta `amdcolorctl reset` o cierra la
  sesión: la LUT no es persistente en el hardware tras reiniciar.
- No se modifica la EFI, el VBIOS, la identidad PCI `1002:73ff`, SIP ni
  authenticated root.

---

## Estructura

```text
Sources/Core/    LUT, matemática, perfiles, estado, motor
Sources/CLI/     amdcolorctl
Sources/App/     SwiftUI
Resources/       Info.plist
scripts/         build, install, uninstall, test
```

## Licencia

GPL-2.0, la misma del repositorio. Usa solo APIs públicas de CoreGraphics.

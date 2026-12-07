# Control de color en macOS — Radeon 610M (Mendocino)

Informe técnico previo al prototipo `utilities/AMDColorControl/`.

Fecha: 2026-12-07 · Equipo: HP 14-em0021la · macOS Sequoia 15.8.3 (24H241) ·
GPU: Radeon 610M (`1002:1506`, Mendocino, RDNA2) · Panel: eDP 1920×1080.

---

## 1. Resumen ejecutivo

macOS **sí** permite modificar la salida de color del panel interno desde
espacio de usuario, pero solo con una **LUT gamma 1D por canal**:

- API pública: `CGSetDisplayTransferByTable` / `CGGetDisplayTransferByTable`.
- Capacidad real del framebuffer AMD: **256 entradas × 3 canales**, 12 bits
  internos (`IOFBGammaWidth = 12`).
- La LUT se aplica **después del compositor y después del CSC** del *display
  pipe* de AMD. Por eso afecta a todo lo que se muestra en ese panel, incluido
  Metal, vídeo y juegos; no es una superposición ni un perfil ICC.
- `screencapture` y `CGDisplayCreateImage` capturan el framebuffer **antes**
  de la LUT. Las capturas no muestran el ajuste; eso no significa que no se
  aplique físicamente.

Con esa LUT se pueden implementar de forma real y verificable:

| Control | Implementable | Mecanismo |
| --- | --- | --- |
| Temperatura de color | **Sí** | Escalado independiente R/G/B de la LUT |
| Brillo digital | **Sí** | Ganancia multiplicativa de la LUT |
| Contraste | **Sí** | Expansión alrededor de 0,5 en la LUT |
| Gamma | **Sí** (extra) | Exponente por entrada |
| Saturación | **No** con API pública | Requiere matriz 3×3 / 3D LUT |
| Matiz | **No** con API pública | Requiere matriz 3×3 |
| “Juegos vívidos” | **No** | Transformación multicapa; requiere matriz/3D LUT |
| Corrección de daltonismo | **No** | Matriz/3D LUT específica |

La saturación 140 del perfil Adrenalin **se guarda y se muestra**, pero el
prototipo **no la aplica**. No se simula. Aplicarla exigiría la Fase 2
(programar el CSC del *display pipe* desde RembrandtGfx o un kext propio), con
riesgos que se detallan en la sección 7.

---

## 2. Ruta gráfica real

```
App (Metal / CoreAnimation / AVFoundation)
        │
        ▼
WindowServer / compositor (color management por ventana)
        │
        ▼
AMDRadeonX6000 (framebuffer de Apple, identidad Navi23)
        │  DCN 3.1.x display pipe
        ├─ MPC: CSC de salida (RGB/YCbCr, profundidad, espacio)
        ├─ LUT gamma post-CSC  ◄── CGSetDisplayTransferByTable
        └─ OTG → PHY → eDP
        │
        ▼
Panel interno 1920×1080
```

### 2.1 RembrandtGfx

`RembrandtGfx` es un plugin de Lilu que:

- publica el silicio Mendocino como un acelerador compatible con la pila
  `AMDRadeonX6000` de Apple;
- realiza el descubrimiento de IP, el remapeo de registros DCN
  (`dcnremap.hpp`) y el *handoff* del framebuffer GOP;
- gestiona backlight, DMUB, SMU y rutas de diagnóstico.

**No implementa color, gamma, CSC ni LUT.** No hay ninguna función de color en
`src/RembrandtGfx/`. El driver de Apple es quien programa el *display pipe* y
la LUT gamma. Esto es importante: la Fase 1 no necesita tocar RembrandtGfx.

### 2.2 Evidencia de que la LUT es de hardware

```text
$ ioreg -c IOFramebuffer -l -w 0 | grep -i gamma
"IOFBGammaCount" = 256
"IOFBGammaWidth" = 12
"IOFBGammaHeaderSize" = 0
```

Clases de Apple observadas en el acelerador X6000:

- `IOAccelDisplayPipePostCSCGammaVID`
- `AMDRadeonX6000_AmdGammaTable`

El nombre `PostCSCGamma` confirma que la gamma se aplica **después** de la
conversión de color del *pipe*, no en la etapa de composición de la app.

### 2.3 Capacidad y lectura

```text
display=1535231424 builtin=1 active=1 online=1
gammaTableCapacity=256
CGGetDisplayTransferByTable -> 256 entradas
r[0]=0.000000  r[128]=0.501961  r[255]=1.000000
g[0]=0.000000  g[128]=0.501961  g[255]=1.000000
b[0]=0.000000  b[128]=0.501961  b[255]=1.000000
```

La tabla leída es la identidad (o la calibración activa del sistema). El
framebuffer acepta 256 entradas float en `[0,1]` y las interpola a su formato
interno.

### 2.4 Prueba reversible

Se aplicó una ganancia roja de 0,55 sobre la tabla:

```text
CGSetDisplayTransferByTable -> e=0
readback: r[128]=0.2761  g[128]=0.5020  b[128]=0.5020
restaurado -> r[128]=0.501961
```

El cambio se leyó de vuelta y se restauró. Es una modificación real de la
salida, no una preferencia de la app.

### 2.5 Capturas

Antes y después de aplicar la ganancia roja se capturó la misma región:

```text
aabd3ae2b26c02001de91c036c6017d111acb3868d46f872bf061a6cef18b0db  before.png
aabd3ae2b26c02001de91c036c6017d111acb3868d46f872bf061a6cef18b0db  after.png
```

Idénticas. `screencapture` no captura la LUT. En este equipo, además, la
captura no incluyó el contenido de las ventanas (solo el fondo y la barra de
menús), lo que indica que lee un framebuffer distinto de la composición viva
(probablemente el GOP que usa RembrandtGfx). En cualquier caso, no sirve para
verificar el ajuste. Por tanto:

- **las capturas no sirven para verificar el ajuste**;
- **no se debe concluir que el ajuste no se aplica**;
- la verificación física es visual y con lectura/escritura de la LUT.

---

## 3. Mecanismos de gestión de color en macOS

### 3.1 LUT gamma de display (el que usamos)

- API: `CGSetDisplayTransferByTable`, `CGGetDisplayTransferByTable`,
  `CGSetDisplayTransferByFormula`, `CGSetDisplayTransferByByteTable`.
- Ámbito: **toda la salida física del display**, después del compositor.
- Entradas: 256 por canal en este framebuffer.
- Persistencia: la LUT vive en el hardware/WindowServer hasta que se cambia,
  se restaura con `CGDisplayRestoreColorSyncSettings` o el driver la recarga
  en un *modeset*.
- Requiere: usuario con sesión gráfica; no requiere root ni SIP.
- No requiere kext, MMIO ni cambios de EFI.

### 3.2 Perfiles ICC / ColorSync

- `ColorSyncProfileCreateWithDisplayID`, `ColorSyncDeviceSetCustomProfiles`.
- Ámbito: aplicaciones que gestionan color (Safari, Preview, Fotos, apps
  CoreGraphics con perfiles). No es una transformación global del
  framebuffer.
- Un juego Metal que escribe directamente en el *drawable* no pasa por el
  perfil ICC de la misma forma.
- No sirve para el objetivo “todo el contenido, incluido Roblox”.

### 3.3 Night Shift / True Tone

- APIs privadas (`CBBlueLightClient`, CoreBrightness), no documentadas.
- Night Shift también actúa sobre la LUT gamma.
- No se usa en el prototipo: no es una API pública estable y puede entrar en
  conflicto con la LUT propia.

### 3.4 Matrices, 3D LUT y saturación

No hay API pública de macOS para cargar una matriz 3×3 o una 3D LUT en el
*display pipe* de un framebuffer de terceros. Las APIs públicas de
CoreGraphics solo exponen la LUT 1D por canal.

Una LUT 1D por canal **no puede mezclar canales**. La saturación y el matiz
necesitan, como mínimo:

```
R' = a11·R + a12·G + a13·B
G' = a21·R + a22·G + a23·B
B' = a31·R + a32·G + a33·B
```

o una 3D LUT. Con tres tablas independientes `R'(R)`, `G'(G)`, `B'(B)` no se
puede construir esa mezcla. Por eso el prototipo no afirma implementar
saturación ni matiz.

---

## 4. Qué puede implementarse realmente

### 4.1 Temperatura de color

Se calcula la radiación de cuerpo negro para la temperatura pedida, se
normaliza respecto a 6500 K y se aplica como ganancia por canal:

```
R' = R · sR(T)
G' = G · sG(T)
B' = B · sB(T)
```

Rango del prototipo: **4000–10000 K**, paso 100 K. 6500 K es neutro.
7000 K produce un tono ligeramente más frío (rojo algo menor, azul algo
mayor). No es una emulación exacta de Adrenalin, pero es una transformación
real de la salida.

### 4.2 Brillo digital

Ganancia multiplicativa:

```
ganancia = 1 + brillo / 200      (brillo en −100…100)
```

- `0` → ×1,00 (neutro)
- `−100` → ×0,50
- `+100` → ×1,50 (puede recortar altas luces)

No cambia el backlight físico. Es el mismo tipo de “brillo” digital que
ofrecen los paneles de AMD/Intel; las teclas de brillo del portátil siguen
actuando sobre el backlight.

### 4.3 Contraste

```
salida = (entrada − 0,5) · (contraste / 100) + 0,5
```

Rango: **0–200**, neutro 100. A 0 todo se vuelve gris medio; a 200 se expande
la escala. El recorte final se limita a `[0,1]`.

### 4.4 Gamma

```
salida = entrada ^ gamma
```

Rango: **0,5–2,5**, neutro 1,0. Es un control adicional, no pedido en la
tabla inicial, pero útil para compensar la respuesta del panel.

### 4.5 Perfiles y persistencia

- Perfil neutro: 6500 K, brillo 0, contraste 100, gamma 1, saturación 100.
- Perfil Adrenalin: 7000 K, brillo 0, contraste 100, gamma 1,
  **saturación 140 y matiz 0 almacenados pero no aplicados**.
- Perfiles personalizados: se guardan en JSON.
- Estado y línea base de la LUT: se guardan en
  `~/Library/Application Support/AMDColorControl/`.
- La línea base permite desactivar y volver exactamente a la tabla anterior.

### 4.6 Inicio de sesión

Un `LaunchAgent` de usuario ejecuta el CLI con `apply --saved`. No requiere
root, no modifica la EFI y no carga ningún kext.

---

## 5. Qué no puede implementarse con la Fase 1

| Función | Motivo | Estado en el prototipo |
| --- | --- | --- |
| Saturación 140 | Requiere matriz/3D LUT | Se muestra y se guarda; **no se aplica** |
| Matiz | Requiere matriz/3D LUT | Se muestra y se guarda; **no se aplica** |
| “Juegos vívidos” | Transformación multicapa | **No implementado** |
| Corrección de daltonismo | Matriz/3D LUT específica | **No implementado** |
| Brillo del backlight | Es otro control (Panel/AppleBacklight) | **No implementado** |
| Perfil ICC global | ColorSync no es global | **No usado** |

La interfaz debe decirlo claramente. Un control deshabilitado con una nota es
honesto; un slider que no cambia nada sería una simulación.

---

## 6. Cobertura real

El mecanismo de **mayor cobertura es la LUT gamma de display**: se aplica a la
salida física completa después del compositor. ColorSync/ICC solo cubre las
apps que gestionan color; una superposición de ventana no cubre juegos a
pantalla completa ni el cursor. Por eso la Fase 1 usa la LUT.

| Superficie | ¿Afectada por la LUT? | Evidencia / razonamiento |
| --- | --- | --- |
| Finder / escritorio | **Sí** | Es la salida del display |
| Safari (contenido y UI) | **Sí** | Composición + LUT posterior |
| Vídeo (QuickTime, navegador) | **Sí** | Misma salida; el códec no importa |
| Roblox / apps Metal | **Sí, esperado** | El compositor entrega el *drawable* a la misma salida; falta confirmación visual del usuario |
| Capturas (`screencapture`) | **No** | No capturan la LUT; en este equipo tampoco las ventanas (solo fondo y barra de menús; hashes idénticos) |
| Apps con ColorSync | **Sí** (además de su gestión) | La LUT se aplica después de su conversión |
| Monitor externo HDMI/DP | **No probado** | El prototipo usa `CGMainDisplayID()`; el eDP es el principal |
| HDR | **No probado** | La ruta HDR/metadata puede cambiar el *pipe* |

No se afirma cobertura global hasta que el usuario confirme visualmente
Finder, Safari, vídeo y Roblox. La arquitectura predice que sí; la prueba
física es obligatoria.

---

## 7. Fase 2: CSC / matriz en el driver

### 7.1 Qué existe en el hardware

El DCN de Rembrandt/Mendocino tiene bloques MPC con CSC de salida. En
`src/RembrandtGfx/dcnremap.hpp` aparecen, entre otros:

```text
MPC_OUT0_CSC_MODE          remap 0x95a1
MPC_OUT0_CSC_C11_C12_A     remap 0x95a2
MPC_OUT0_CSC_C13_C14_A     remap 0x95a3
MPC_OUT0_CSC_C21_C22_A     remap 0x95a4
MPC_OUT0_CSC_C23_C24_A     remap 0x95a5
MPC_OUT0_CSC_C31_C32_A     remap 0x95a6
MPC_OUT0_CSC_C33_C34_A     remap 0x95a7
```

Son direcciones absolutas generadas para el remapeo DCN 3.0.2 → 3.1.2. **No
están siendo usadas por RembrandtGfx para color**; las programa el driver de
Apple durante el *modeset*.

### 7.2 Referencias abiertas

En Linux/AMDGPU el control de color usa:

- `drm_crtc_enable_color_mgmt` con degamma, CTM (matriz 3×3) y gamma;
- `amdgpu_dm_color.c` (`amdgpu_dm_update_crtc_color_mgmt`,
  `__set_output_csc`, `amdgpu_dm_set_regamma_lut`);
- `dcn30_mpc.c` / `dcn31_mpc.c` (`mpc*_program_output_csc`,
  `mpc*_set_output_csc`).

Eso demuestra que el bloque existe y que Linux lo programa. **No demuestra**
que esas direcciones sean seguras de escribir desde macOS sin validar:

- offset exacto en Mendocino;
- formato de coeficientes (S1.13/S2.13, orden, *clamping*);
- interacción con el CSC que Apple ya programa para RGB/YCbCr;
- *power gating* y DMUB;
- re-programación en cada *modeset*, suspensión o reset de GPU.

La tabla de remapeo que usa RembrandtGfx no incluye registros `3DLUT` /
`MPC_3DLUT`; no se asume que Mendocino los exponga. Si existieran, serían otra
vía para saturación/matiz, pero requerirían la misma validación.

### 7.3 Resultado de la investigación (2026-12-07)

El informe completo está en
[`COLOR-CONTROL-PHASE2.md`](COLOR-CONTROL-PHASE2.md). Resumen:

- Mendocino es DCN 3.1.6; los 14 registros MPC/CSC tienen los mismos offsets
  que 3.1.2 (`0x95a0`–`0x95ad`) y los mismos campos de bits.
- Los coeficientes son S2.13, 12 valores en 6 registros, matriz 3×4 por filas.
- Apple tiene una ruta interna completa: transacción de color matrix de
  `IOAccelDisplayPipe` → `AmdFbPresenter` → DAL → `mpc3_set_output_csc`.
- Esa ruta **no es accesible desde una app normal**:
  `IOAccelDisplayPipeUserClient2::setPipeIndex` exige el entitlement privado
  `com.apple.private.hid.client.event-monitor` y acceso exclusivo al pipe.
  En esta máquina devuelve `0xe00002c5` (`kIOReturnExclusiveAccess`).
- No existe `CGSetDisplayTransferByMatrix`, ni una SPI de SkyLight, ni un
  atributo AGDC de color matrix. El mutador del display tool está deshabilitado.
- No se ha leído el CSC real del eDP ni se ha escrito MMIO.

### 7.4 Por qué no se hace ahora

1. Escribir MMIO desde un kext sin validar puede dejar el panel en negro o
   provocar un reset del *display pipe*.
2. Apple puede reescribir el CSC en cada *modeset*; habría que engancharse a la
   ruta de commit o reaplicar después, con riesgo de *race*.
3. El CSC de salida se usa también para YCbCr/RGB y profundidad; pisarlo
   puede romper HDMI, HDR o el color de arranque.
4. No hay una API pública que lo exponga; el prototipo de Fase 1 ya cubre
   temperatura/brillo/contraste/gamma sin tocar el kext.
5. La saturación/matiz son la única función que falta; el coste/riesgo no
   está justificado sin una prueba en hardware y una ruta de recuperación.

**Conclusión:** la Fase 2 es técnicamente posible solo por la vía del kext,
pero no está implementada ni validada. No se debe presentar como disponible.
El siguiente paso seguro es una lectura read-only del CSC en el eDP (fase K0
del informe), no una escritura.

---

## 8. Riesgos de la Fase 1

| Riesgo | Mitigación |
| --- | --- |
| Tabla inválida o fuera de rango | La API devuelve `kCGErrorRangeCheck`; se valida `[0,1]` y el número de entradas |
| Pérdida de la tabla original | Se guarda `baseline` en disco antes de escribir |
| Apagón o artefacto visual | Perfil conservador; “Desactivar” restaura la línea base |
| *Modeset* / cambio de resolución | Callback `CGDisplayRegisterReconfigurationCallback` reaplica |
| Reinicio | `LaunchAgent` aplica el perfil guardado al iniciar sesión |
| Night Shift u otra app | Composición de LUT; puede haber doble transformación; no se usa Night Shift |
| Capturas no reflejan el cambio | Documentado; no se usa como prueba |
| Saturación no aplicada | La UI lo indica y el `status` lo reporta |
| Gatekeeper | App ad-hoc firmada; se compila localmente |
| Suspensión | No implementada en este port; no se prueba |

No se modifica la EFI, el VBIOS, la identidad PCI, Metal ni SIP.

---

## 9. Arquitectura recomendada (y entregada)

```
utilities/AMDColorControl/
  Sources/Core/
    ColorProfile.swift      modelo, rangos, perfiles
    GammaTable.swift        tabla R/G/B y comparación
    GammaController.swift   CGSet/CGGetDisplayTransferByTable
    ColorMath.swift         temperatura, brillo, contraste, gamma
    StateStore.swift        JSON en Application Support
    ColorEngine.swift       aplicar/desactivar/reset, línea base
  Sources/CLI/main.swift    amdcolorctl
  Sources/App/              app SwiftUI
  Resources/Info.plist
  scripts/build.sh          swiftc → .app + CLI
  scripts/install.sh        ~/Applications + LaunchAgent
  scripts/uninstall.sh
  scripts/test.sh
```

Principios:

- solo APIs públicas de CoreGraphics;
- sin kext, sin MMIO, sin root;
- línea base persistente y restauración explícita;
- la UI no ofrece como “aplicado” lo que no se aplica;
- todo el estado es inspeccionable en JSON.

---

## 10. Pruebas necesarias

### 10.1 Automáticas (ejecutables ahora)

1. `CGDisplayGammaTableCapacity == 256`.
2. Lectura de la tabla y comprobación de 256 entradas.
3. Aplicar un perfil fuerte, leer de vuelta y comprobar diferencia.
4. Desactivar y comprobar que la tabla vuelve a la línea base.
5. Capturas antes/después: hashes idénticos (la LUT no se captura).
6. `status --json` coherente con el estado guardado.

### 10.2 Físicas (requieren confirmación del usuario)

1. Finder/escritorio: el tono cambia al activar 7000 K.
2. Safari: texto e imágenes cambian.
3. Vídeo: reproducción local y en navegador.
4. Roblox/Metal: el juego cambia, sin *stutter* ni *gpuRestart*.
5. Capturas: siguen saliendo sin el tinte (comportamiento esperado).
6. Cambio de resolución: el ajuste se reaplica o se restaura.
7. Reinicio: el `LaunchAgent` reaplica el perfil.
8. Activar/desactivar: la salida vuelve al color original.
9. Restauración: `reset` deja la tabla del perfil de ColorSync.

### 10.3 Criterio de éxito

- La LUT se aplica y se lee de vuelta.
- Finder, Safari, vídeo y Roblox muestran el cambio.
- Desactivar restaura el color original.
- No hay regresiones de Metal, Roblox, EFI ni arranque.
- Saturación/matiz se reportan como no aplicados, sin simulación.

---

## 11. Conclusión

La Fase 1 es viable y suficiente para temperatura, brillo digital, contraste y
gamma en todo el panel, incluidas apps Metal. La Fase 2 solo es necesaria para
saturación, matiz, “Juegos vívidos” y corrección de daltonismo; requiere
programar el CSC del DCN desde el kext y no debe hacerse sin validación
específica de Mendocino.

El prototipo entregado implementa la Fase 1, guarda el perfil Adrenalin con
saturación 140 pero **no aplica** saturación ni matiz, y documenta la
diferencia entre cambio de contenido, cambio de salida física y capturas.

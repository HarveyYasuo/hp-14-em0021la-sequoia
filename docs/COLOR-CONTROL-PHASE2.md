# Fase 2: saturación real por CSC en Mendocino

Estado: **investigación cerrada. Implementación no realizada.**
Fecha: 2026-12-07.
Rama: `exp/amd-color-control`.
Alcance: HP 14-em0021la, Ryzen 5 7520U, Radeon 610M (`1002:1506`),
macOS Sequoia 15.8.3, RembrandtGfx.

Este documento es el informe de la Fase 2. La Fase 1 (LUT gamma de
CoreGraphics) sigue intacta y es la única función de color aplicada por
`AMDColorControl`.

---

## 1. Veredicto

| Pregunta | Respuesta |
| --- | --- |
| ¿Existe el CSC de salida en Mendocino? | Sí, DCN 3.1.6, offsets idénticos a DCN 3.1.2. |
| ¿Se puede programar desde una app normal? | **No.** `setPipeIndex` exige el entitlement privado `com.apple.private.hid.client.event-monitor` y acceso exclusivo al pipe. |
| ¿Hay una API pública o SPI de CoreGraphics/SkyLight? | No. No existe `CGSetDisplayTransferByMatrix` ni equivalente. |
| ¿Apple tiene una ruta interna? | Sí: transacción de color matrix de `IOAccelDisplayPipe` → `AmdFbPresenter` → DAL → `mpc3_set_output_csc`. |
| ¿Se puede reutilizar esa ruta desde RembrandtGfx? | Solo con una modificación del kext y escritura MMIO validada; no se ha hecho. |
| ¿Está implementada la saturación? | **No.** El control sigue deshabilitado y no se simula. |
| ¿Se tocó EFI, VBIOS, PCI ID, Metal, SIP o RembrandtGfx? | **No.** |

La Fase 2 es **arquitectónicamente posible**, pero no es una vía segura y
verificable desde espacio de usuario. La única vía restante es un cambio en
RembrandtGfx con MMIO directo, que requiere validación read-only previa y una
prueba física con recuperación. No se ejecutó ninguna escritura MMIO.

---

## 2. Criterio de aceptación

La saturación debe:

- operar sobre la matriz CSC, no sobre brillo, contraste ni temperatura;
- ir de 0 (gris) a 200, con 100 neutro;
- ser reversible con restauración exacta;
- verse en Finder, Safari, vídeo y Roblox/Metal;
- sobrevivir a cambio de resolución, suspensión y reinicio;
- no dejar el panel inutilizable si falla.

Nada de esto se puede afirmar todavía. No hay una sola prueba visual de
saturación CSC en esta 610M.

---

## 3. Pipeline de color de Mendocino

```text
App (Metal, Core Animation, CoreGraphics, vídeo)
        │  superficies RGBA
        ▼
WindowServer / SkyLight
        │  scanout
        ▼
DCN 3.1.6 (Mendocino)
  HUBP → DPP (degamma, CSC de entrada, shaper/3D LUT si existe)
        → MPC (blending, gamut remap, MPC_OUT CSC 3×4)
        │  RGB o YCbCr
        ▼
Gamma post-CSC (LUT 256×3, 12 bits)   ◄── Fase 1: CGSetDisplayTransferByTable
        │
        ▼
OTG → eDP → panel interno
```

Puntos importantes:

- La LUT de la Fase 1 es **posterior** al CSC. Por eso la Fase 1 no puede
  mezclar canales y la Fase 2 sí.
- El CSC de salida es el bloque correcto para saturación: está después del
  compositor y antes de la gamma/OTG.
- El nombre `IOAccelDisplayPipePostCSCGammaVID` y el orden de
  `applyTransactionToHardware` (CSC `0x10` antes de post-CSC gamma `0x100`)
  confirman el orden.

---

## 4. Mendocino es DCN 3.1.6

Evidencia:

- El port lo documenta como DCN 3.1.6 y normaliza la revisión a 3.1.2 para el
  DAL de Apple.
- `docs/porte-610m/generated/dcnremap-302-to-316.hpp` se generó comparando los
  cabeceras Linux `dcn_3_0_2` y `dcn_3_1_6`.
- `src/RembrandtGfx/dcnremap.hpp` usa el mapa 3.0.2 → 3.1.2, que coincide con
  3.1.6 en los registros MPC/CSC.

Comparación de los cabeceras Linux v6.12:

| Métrica | Resultado |
| --- | --- |
| Registros en 3.1.2 | 6402 |
| Registros en 3.1.6 | 6672 |
| Registros comunes | 6402 |
| Offsets distintos en comunes | **0** |
| Registros solo en 3.1.6 | 270 |
| Campos de máscara MPC comunes | 3308 |
| Campos de máscara MPC distintos | **0** |
| Offsets CSC distintos | **0** |

Los 270 registros nuevos de 3.1.6 no incluyen MPC/CSC. Los 47 campos de bits
que cambian entre 3.1.2 y 3.1.6 (según el análisis del port) no están en
HUBP/DPP/MPC/OPTC/DIG/DP.

Conclusión: **compatibilidad arquitectónica de mapa de registros probada**.
No es lo mismo que compatibilidad de acceso o de comportamiento en esta
máquina, que sigue sin probarse.

---

## 5. Registros CSC y formato

### 5.1 Direcciones (DCN 3.1.2 y 3.1.6)

| Registro | Offset (dword) |
| --- | ---: |
| `MPC_OUT_CSC_COEF_FORMAT` | `0x95a0` |
| `MPC_OUT0_CSC_MODE` | `0x95a1` |
| `MPC_OUT0_CSC_C11_C12_A` | `0x95a2` |
| `MPC_OUT0_CSC_C13_C14_A` | `0x95a3` |
| `MPC_OUT0_CSC_C21_C22_A` | `0x95a4` |
| `MPC_OUT0_CSC_C23_C24_A` | `0x95a5` |
| `MPC_OUT0_CSC_C31_C32_A` | `0x95a6` |
| `MPC_OUT0_CSC_C33_C34_A` | `0x95a7` |
| `MPC_OUT0_CSC_C11_C12_B` | `0x95a8` |
| `MPC_OUT0_CSC_C13_C14_B` | `0x95a9` |
| `MPC_OUT0_CSC_C21_C22_B` | `0x95aa` |
| `MPC_OUT0_CSC_C23_C24_B` | `0x95ab` |
| `MPC_OUT0_CSC_C31_C32_B` | `0x95ac` |
| `MPC_OUT0_CSC_C33_C34_B` | `0x95ad` |

En el mapa de RembrandtGfx (DAL 3.0.2 → hardware 3.1.x):

```text
{0x9594, 0x95a0, "MPC_OUT_CSC_COEF_FORMAT"},
{0x9595, 0x95a1, "MPC_OUT0_CSC_MODE"},
{0x9596, 0x95a2, "MPC_OUT0_CSC_C11_C12_A"},
...
```

RembrandtGfx no escribe estos registros para color; solo los remapea si el DAL
los toca.

### 5.2 Campos

`MPC_OUT0_CSC_MODE`:

| Campo | Bits | Valor |
| --- | --- | --- |
| `MPC_OCSC_MODE` | `[1:0]` | 0 = disable, 1 = conjunto A, 2 = conjunto B |
| `MPC_OCSC_MODE_CURRENT` | `[9:7]` | modo activo en hardware (lectura) |

`MPC_OUT_CSC_COEF_FORMAT`:

| Campo | Bit |
| --- | --- |
| `MPC_OCSC0_COEF_FORMAT` | 0 |
| `MPC_OCSC1_COEF_FORMAT` | 1 |
| `MPC_OCSC2_COEF_FORMAT` | 2 |
| `MPC_OCSC3_COEF_FORMAT` | 3 |

Linux escribe `0` (formato S2.13). No se ha leído el valor real del eDP.

### 5.3 Coeficientes

Cada registro contiene dos coeficientes S2.13:

```text
C11_C12: C11 en [15:0], C12 en [31:16]
C13_C14: C13 en [15:0], C14 en [31:16]
C21_C22: C21 en [15:0], C22 en [31:16]
C23_C24: C23 en [15:0], C24 en [31:16]
C31_C32: C31 en [15:0], C32 en [31:16]
C33_C34: C33 en [15:0], C34 en [31:16]
```

Son 12 valores, matriz 3×4 en orden de filas:

```text
[ C11 C12 C13 C14 ]
[ C21 C22 C23 C24 ]
[ C31 C32 C33 C34 ]
```

`C14`, `C24`, `C34` son los offsets. Apple los usa y además les suma un
`epsilon` de `2^-8` en `AmdFbPresenter::saveCscTransaction` antes de
programarlos (índices 3, 7 y 11). Ese detalle hay que reproducirlo o validarlo:
puede ser un requisito del hardware o una forma de forzar el cambio.

### 5.4 S2.13

Linux `convert_float_matrix()` en `display/dc/basics/conversion.c`:

```c
#define S2D13_MIN (-3 * DIVIDER)
#define S2D13_MAX ( 3 * DIVIDER)

reg_value = fixed_point_to_int_frac(
    dc_fixpt_clamp(value, min_2_13, max_2_13), 2, 13);
```

Equivalente:

```text
q = clamp(round(x * 8192), -24576, 24576)
q16 = q & 0xFFFF
```

Ejemplos:

| Valor | S2.13 |
| ---: | ---: |
| `1.0` | `0x2000` |
| `0.5` | `0x1000` |
| `-0.7152` | `0xE91D` |
| `0.2126` | `0x06CE` |
| `0.0722` | `0x024F` |

Rango útil de la matriz de saturación a 200 %: diagonal máxima `1.9278`,
off-diagonal mínima `-0.7152`. Cabe en `[-3, 3]`; no se recorta.

### 5.5 Punto de intercepción en RembrandtGfx

RembrandtGfx implementa los callbacks `dalAtomReadRegister32` /
`dalAtomWriteRegister32` que el DAL de Apple usa para todo acceso a registros
(`src/RembrandtGfx/display.cpp`). Eso permite, sin mapear el BAR por su cuenta:

- observar cada escritura del DAL a `MPC_OUT*_CSC_*` (solo lectura/log);
- leer el modo y los 12 coeficientes antes de escribir;
- aplicar el remapeo 3.0.2 → 3.1.x que ya usa el driver;
- escribir en el mismo espacio de direcciones que el DAL.

El punto seguro para una lectura K0 es el final de `commit_streams` o el propio
callback de escritura, nunca el arranque. RembrandtGfx **no** programa color
hoy; solo remapea si el DAL toca esos registros.

---

## 6. Fórmula de saturación

Sea `s = saturación / 100` (0…2). Luminancia Rec.709:

```text
Lr = 0.2126
Lg = 0.7152
Lb = 0.0722
L  = Lr·R + Lg·G + Lb·B
```

Salida:

```text
R' = L + s·(R − L)
G' = L + s·(G − L)
B' = L + s·(B − L)
```

Matriz:

```text
a = 1 − s

      [ s + a·Lr   a·Lg      a·Lb      0 ]
M  =  [ a·Lr       s + a·Lg  a·Lb      0 ]
      [ a·Lr       a·Lg      s + a·Lb  0 ]
```

Propiedades:

- `s = 0` → las tres filas son `[Lr, Lg, Lb, 0]` → escala de grises.
- `s = 1` → identidad.
- `s = 2` → 200 %; los off-diagonal son negativos y la diagonal supera 1.
- Los offsets son 0; si Apple exige el epsilon, se suma `2^-8` a `C14/C24/C34`.

Ejemplo a 140 % (`s = 1.4`):

```text
[ 1.314960  -0.286080  -0.028880  0 ]
[ -0.085040  1.113920  -0.028880  0 ]
[ -0.085040 -0.286080   1.371120  0 ]
```

Registros A (S2.13 empaquetado):

```text
C11_C12 = 0xF6D82A14
C13_C14 = 0x0000FF13
C21_C22 = 0x23A5FD47
C23_C24 = 0x0000FF13
C31_C32 = 0xF6D8FD47
C33_C34 = 0x00002BE0
```

Ejemplo a 200 % (`s = 2.0`):

```text
[ 1.787400  -0.715200  -0.072200  0 ]
[ -0.212600  1.284800  -0.072200  0 ]
[ -0.212600 -0.715200   1.927800  0 ]
```

Registros A:

```text
C11_C12 = 0xE91D3932
C13_C14 = 0x0000FDB1
C21_C22 = 0x291DF932
C23_C24 = 0x0000FDB1
C31_C32 = 0xE91DF932
C33_C34 = 0x00003DB1
```

No se ha escrito ninguno de estos valores en hardware.

---

## 7. Cómo programa Apple el CSC

La ruta interna existe y está completa en los binarios analizados
(`v793-private`; revalidar símbolos/offsets contra la kernel collection actual
15.8.3 antes de confiar en ella).

```text
IOAccelDisplayPipeUserClient2
  transaction_begin        (método 4)
  transaction_end          (método 8)
        │  IOAccelDisplayPipeTransactionArgs (280 bytes)
        │  flags/dirty bit 0x40
        │  matriz en +0xB0..+0xDF
        │  args en +0xE0..+0xF7
        ▼
IOAccelDisplayPipe::transaction_end
  copia la matriz al estado del pipe (offsets 0x108..0x130)
        ▼
AMDAccelDisplayPipe::executeTransaction
  IOAccel dirty 0x40 → AMD pipe dirty 0x10
  copia 6 qwords (12 floats) a _AMD_PIPE_COLOR_MATRIX
        ▼
AMDRadeonX6000_AmdFbPresenter::handleTransactions
  bit 0x10 → saveCscTransaction()
        ▼
AmdFbPresenter::applyTransactionToHardware
  bit 0x10 → DAL vtable +0x1b0
  { fbIndex, &matrix, 12 }
        ▼
AmdDalServices::updateColorMatrix(const AmdFbColorMatrix *)
        ▼
AmdDalDisplay::updateGamutRemap()
        ▼
mpc3_set_output_csc()
  MPC_OUT_CSC_COEF_FORMAT = 0
  MPC_OUT0_CSC_MODE = coef A/B
  6 registros de coeficientes
```

Detalles observados:

- `IOAccelDisplayPipeUserClient2::sDisplayMethodDescs` (binario analizado):
  `transaction_end` exige `structureInputSize = 280`.
- El método 0 `setPipeIndex` pide 1 escalar de entrada y 1 de salida.
- No hay ningún método de color matrix en la tabla del user client. La matriz
  viaja dentro de los argumentos de la transacción, no en un método propio.
- `IOAccelDisplayPipe` sí tiene `set_current_pipe_color_matrix`, pero es
  interna; no está expuesta al user client.
- `AmdFbPresenter::saveCscTransaction` copia 48 bytes (12 floats) y suma
  `2^-8` a `C14/C24/C34` si una capacidad del DAL lo indica.
- `AmdFbPresenter::getPropertiesForUserClient` puede publicar el CSC cacheado
  como `Cached Data → CSC → {Red, Green, Blue}` en IORegistry, pero solo con
  un flag de debug del driver activo. Ahora está desactivado.

---

## 8. Prueba de acceso desde espacio de usuario

Se compiló un probe IOKit mínimo y se ejecutó en esta máquina. Solo abre el
user client y hace lecturas; no envía ninguna transacción CSC y no escribe
MMIO.

```c
io_service_t svc = /* IOServiceMatching("IOGraphicsAccelerator2") */;
io_connect_t conn = 0;
IOServiceOpen(svc, mach_task_self(), 4, &conn);      // type 4 = display pipe
IOConnectCallStructMethod(conn, 2, NULL, 0, caps, &size);  // capabilities
IOConnectCallScalarMethod(conn, 0, &in, 1, &out, &count);  // set_pipe_index(0)
IOConnectCallScalarMethod(conn, 4, NULL, 0, &tid, &count);  // transaction_begin
```

Resultado real:

```text
[0] name=AMDRadeonX6000_AMDNavi23GraphicsAccelerator
    open(type=4)=0x0
    get_capabilities_data=0x0 size=64
    get_display_mode_scaler=0xe00002d9
    set_pipe_index(0)=0xe00002c5
    transaction_begin=0xe00002d9
```

Interpretación:

- `0x0`: abrir el user client de display pipe **sí** está permitido.
- `0xe00002d9` (`kIOReturnNotAttached`): no hay pipe adjunto todavía.
- `0xe00002c5` (`kIOReturnExclusiveAccess`): `setPipeIndex` rechaza la
  operación.

El probe no está firmado (`code object is not signed at all`) y SIP está
habilitado (`csr-active-config = 0`), así que no puede tener el entitlement
privado. La comprobación de `doesEntitlementExist` falla por diseño.

Código de `IOAccelDisplayPipeUserClient2::setPipeIndex`:

```text
1. busca el display pipe por índice;
2. comprueba doesEntitlementExist("com.apple.private.hid.client.event-monitor");
3. comprueba que el pipe no tenga ya un user_client;
4. solo entonces llama a set_user_client(this).
```

Si falla el entitlement **o** el pipe ya tiene cliente, devuelve
`0xe00002c5`. En esta máquina hay tres `IOAccelDisplayPipeUserClient2` vivos y
nuestro proceso no tiene el entitlement privado. Por tanto, no hay forma de
adjuntarse ni de enviar la transacción.

Añadir `com.apple.private.hid.client.event-monitor` a una app ad-hoc no es
posible sin desactivar AMFI/SIP, que está prohibido. No es una solución
aceptable.

### 8.1 Otras APIs comprobadas

| Vía | Resultado |
| --- | --- |
| `CGSetDisplayTransferByTable` | Solo LUT 1D; no mezcla canales. |
| `CGSetDisplayTransferByMatrix` | No existe en el SDK ni en el binario. |
| `SLSSetDisplayTransferByMatrix` | No existe. |
| `AGDC` `vendor_doDeviceAttribute` | Solo controller, power, link, DP training, EDID, scanout, test pattern; no color matrix. |
| `AmdFbDisplayToolCommandParser` | El mutador devuelve `0xe00002c7`; el accessor solo lee datos de display path. |
| `IOFramebuffer` / `IOFramebufferUserClient` | Sin atributo CSC documentado; el CSC solo aparece como dato de debug. |
| `IOAccelDisplayPipe` color matrix | Interna; el user client no la expone. |

---

## 9. Tabla de compatibilidad Mendocino

| Elemento | Estado | Evidencia |
| --- | --- | --- |
| Mendocino = DCN 3.1.6 | **Verificado** | docs del port, generador 3.0.2→3.1.6 |
| Offsets MPC/CSC 3.1.6 = 3.1.2 | **Verificado** | diff de 6402 registros, 0 diferencias |
| Campos de bits MPC/CSC iguales | **Verificado** | 3308 campos, 0 diferencias |
| Formato S2.13, 12 coeficientes, 6 registros | **Verificado en Linux** | `conversion.c`, `dcn30_mpc.c`, `sh_mask` |
| Modo `[1:0]` 0/1/2 | **Verificado en Linux** | `inc_mpc.h`, `sh_mask` |
| Ruta Apple de color matrix | **Verificado en binario** | `handleTransactions`, `applyTransactionToHardware`, DAL |
| User client accesible | **Verificado** | probe: `IOServiceOpen(type=4)=0` |
| Adjuntarse al pipe | **Bloqueado** | `setPipeIndex=0xe00002c5` |
| Estado CSC actual del eDP | **Desconocido** | no hay lectura read-only |
| Escritura MMIO segura | **No verificado** | no se escribió nada |
| Reaplicación en modeset/suspensión | **No verificado** | sin prueba física |
| Efecto visual de saturación | **No verificado** | no implementado |

Distinción explícita:

- **Compatible por arquitectura**: los registros y el formato existen y
  coinciden con DCN 3.1.2/3.1.6.
- **Compatible por dispositivo**: no demostrado. Falta leer el estado real,
  escribir y comprobar en esta 610M con Sequoia.

---

## 10. Riesgos de la vía kernel

Si se optara por modificar RembrandtGfx, estos son los riesgos reales:

1. **Panel negro o pipe colgado** por escribir CSC fuera del contexto del DAL
   (power gating, clocks, underflow).
2. **Carrera con modeset/suspensión**: Apple puede reescribir el CSC o apagar
   el bloque entre nuestra lectura y nuestra escritura.
3. **Matriz incorrecta**: orden de filas, offsets, S2.13 vs S1.13, clamp,
   epsilon; un error produce color invertido, recorte o negro.
4. **CSC compartido con YCbCr/HDMI/HDR**: pisarlo puede romper la salida
   externa o el color de arranque.
5. **Sin recuperación visual**: si el panel queda negro, no hay consola; hace
   falta reiniciar o un modo seguro.
6. **Reaplicación**: si Apple reescribe el CSC en cada modeset, hay que
   engancharse al commit; si no, el ajuste desaparece.
7. **Composición con la Fase 1**: la LUT gamma sigue después del CSC; la
   saturación y la gamma se multiplican. Hay que probar la combinación.
8. **Alcance**: 0–200 con `s=2` no recorta, pero valores altos pueden producir
   colores fuera de gama y banding; es esperado, no un fallo.

Mitigaciones obligatorias para una futura implementación:

- boot-arg/flag **off by default**;
- snapshot de los 12 coeficientes y del modo antes de escribir;
- lectura de vuelta y comparación;
- restauración automática si la lectura no coincide;
- watchdog que restaure si la app no confirma en N segundos;
- no escribir si el pipe no está activo;
- no escribir durante el arranque;
- mantener la Fase 1 intacta y desacoplada.

---

## 11. Arquitectura propuesta (no implementada)

```text
AMDColorControl (SwiftUI + CLI)
        │  saturación 0…200, perfiles
        ▼
Nuevo IOUserClient/sysctl de RembrandtGfx (opt-in)
        │  setSaturation(s), getState(), restore()
        ▼
RembrandtGfx
  ├─ snapshot CSC original (modo + 12 coeficientes)
  ├─ calcula M(s) en S2.13
  ├─ escribe en el pipe activo (MPC_OUT0) en un punto seguro
  ├─ lee de vuelta y valida
  └─ restaura en disable/error/modeset/suspensión
        ▼
DCN 3.1.6 → eDP
```

Fases de implementación, en orden:

### Fase K0: lectura read-only

- Añadir a RembrandtGfx un log de solo lectura, activado por boot-arg, que
  imprima al final de `commit_streams`:
  - `MPC_OUT0_CSC_MODE` (modo actual `[9:7]`);
  - `MPC_OUT_CSC_COEF_FORMAT`;
  - los 12 coeficientes A/B;
  - el índice de pipe/OPP activo.
- No escribir nada.
- Objetivo: saber si Apple usa el CSC en eDP y cuál es la matriz base.

### Fase K1: escritura controlada

- Solo si K0 demuestra que el bloque está activo y estable.
- Escribir primero una **identidad** (sin cambio visual) y leer de vuelta.
- Luego una matriz de saturación suave (p. ej. 110 %) y comprobar.
- Restaurar siempre al valor capturado.

### Fase K2: integración

- User client/sysctl con saturación, estado y restore.
- La app aplica y persiste; el LaunchAgent reaplica.
- Hooks de modeset/suspensión.
- Pruebas físicas completas.

### Fase K3: matiz y otras matrices

- Solo después de validar saturación. Requiere otra matriz 3×3 y la misma
  infraestructura.

---

## 12. Pruebas progresivas

### 12.1 Matemática y unitarias (sin hardware)

- `s=0` → filas iguales a `[Lr, Lg, Lb, 0]`.
- `s=1` → identidad exacta.
- `s=2` → diagonal y off-diagonal esperados.
- S2.13: `1.0=0x2000`, `0.5=0x1000`, `-0.7152=0xE91D`.
- Empaquetado de los 6 registros.
- Clamp `[-3, 3]`.
- Restauración: la matriz capturada se reproduce bit a bit.

### 12.2 Hardware, solo después de K0

1. Lectura del CSC original en eDP.
2. Escritura de identidad y lectura de vuelta.
3. Saturación 110 → 140 → 200, con restauración entre pasos.
4. Finder/escritorio.
5. Safari (texto, imágenes, vídeo).
6. YouTube.
7. Roblox/Metal.
8. Suspensión/reanudación.
9. Cambio de resolución.
10. Reinicio.
11. Recuperación: `reset`, reinicio, modo seguro.

### 12.3 Criterio de éxito

- El cambio se ve en escritorio, vídeo y Metal.
- Desactivar restaura el color original.
- No hay `gpuRestart`, corrupción ni panel negro.
- La Fase 1 sigue funcionando.

Estado actual: **ninguna prueba de hardware de saturación realizada**.

---

## 13. Evidencia que falta

Para pasar de "arquitectónicamente posible" a "implementable y verificable":

1. Valor real de `MPC_OUT0_CSC_MODE` y de los 12 coeficientes en el eDP.
2. Si Apple programa el CSC en cada modeset o solo en una transacción.
3. Qué pipe/MPC/OPP usa el eDP (para no escribir en el bloque equivocado).
4. Estado de clocks/power gating en el punto de escritura propuesto.
5. Si una escritura fuera del DAL surte efecto sin un commit completo.
6. Comportamiento en suspensión, reanudación y cambio de resolución.
7. Tolerancia del hardware a la escritura y a la restauración.
8. Confirmación visual en Finder, Safari, YouTube y Roblox/Metal.

Sin 1–4 no se debe escribir MMIO. Sin 5–8 no se puede afirmar que la función
existe.

---

## 14. Decisión

Se detiene la implementación antes de escribir MMIO.

- La Fase 1 queda congelada y funcional.
- La saturación sigue guardada en el perfil Adrenalin (140) pero **no se
  aplica**.
- La app sigue mostrando saturación y matiz como no aplicados; no se simulan.
- No se modificó RembrandtGfx, la EFI, el VBIOS, el PCI ID, Metal ni SIP.
- El siguiente paso seguro es K0: una lectura read-only del CSC en eDP,
  preferiblemente en una EFI de prueba o con un boot-arg de diagnóstico, no en
  la EFI estable.

Si se autoriza explícitamente el trabajo de kext y la prueba física, el orden
es K0 → K1 → K2, con recuperación y pruebas en cada paso.

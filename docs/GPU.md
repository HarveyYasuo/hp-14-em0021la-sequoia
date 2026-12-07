# GPU — Radeon 610M (Mendocino)

## Qué es

El HP 14-em0021la usa una **Radeon 610M** (`1002:1506`), APU Mendocino con
2 CU RDNA2. No tiene VRAM dedicada: comparte la RAM del sistema (UMA). El
driver **`RembrandtGfx`** adapta el descubrimiento del silicio a la pila
gráfica X6000 de Apple y publica un acelerador Metal.

La identidad que ve macOS está simulada:

```
DeviceProperties:
  PciRoot(0x1)/Pci(0x8,0x1)/Pci(0x0,0x0)
    device-id = 73ff0000      # Navi 23 / RX 6600
    model     = AMD Radeon RX 6600
    ATY,bin_image = <VBIOS local>
```

El usuario no debe esperar que el rendimiento sea el de una RX 6600. Es una
identidad necesaria para que el framebuffer de Apple acepte el dispositivo.

## Memoria: por qué “256 MB” no es el límite

`system_profiler` informa `VRAM (Total): 256 MB`. Es un reporte del
framebuffer, no el pool real. Medido en este equipo:

| Dato | Valor |
| --- | --- |
| `system_profiler` VRAM | 256 MB |
| `inUseVidMemoryBytes` | ~378–496 MiB |
| `vramFreeBytes` | ~33–155 MiB |
| Suma (pool real) | **~506 MiB ≈ 512 MiB de carve-out** |
| GART | **6 GiB** |
| `recommendedMaxWorkingSetSize` (Metal) | 512 MiB |
| `maxBufferLength` (Metal) | 1 GiB |
| Asignación de prueba de 384 MiB | correcta |

En Roblox el uso llegó a **473 MiB** sin `vramEvictionWaitTime` ni page-outs.
El “256 MB” es cosmético y está registrado como pendiente (A14), no como
bloqueo.

## Rendimiento medido

Microprueba Metal propia (sin instalar nada):

| Prueba | Resultado |
| --- | --- |
| FMA FP32, 1M hilos × 8 acumuladores | ~378 GFLOPS |
| Copia vectorial 64 MiB | 27,0 GB/s |
| Copia vectorial 128 MiB | 28,9 GB/s |
| Copia vectorial 256 MiB | 23,9 GB/s |
| `memcpy` CPU de 256 MiB, una hebra | 19,6 GB/s |

Para 2 CU / 128 shaders, el pico teórico FP32 ronda 0,5–0,56 TFLOPS según el
clock efectivo. Los ~378 GFLOPS son un orden razonable (67–78 % del pico
teórico en una prueba corta). El ancho de banda (~29 GB/s) está por debajo del
teórico de LPDDR5-5500; puede ser el motor de copia, el UMD o la ruta UMA. No
se interpreta como fallo.

## Roblox y los 60 FPS

Prueba de 90 s con Roblox en primer plano:

| Métrica | Resultado |
| --- | --- |
| `Device Utilization %` | 19–46 % (media 28 %) |
| CPU `RobloxPlayer` | 98–152 % (media 122 %) |
| VRAM pico | 473 MiB |
| `recoveryCount` / `gpuRestart` | 0 / 0 |

El panel interno es de **59,983 Hz**. El compositor de macOS presenta como
máximo 60 FPS; el `FramerateCap=120` de Roblox no cambia eso. En Windows el
contador puede subir porque el juego renderiza por encima del vsync, pero un
panel de 60 Hz sigue mostrando 60. Para superar 60 FPS visibles hace falta un
monitor externo de mayor refresco.

## Límites actuales

- **Clocks, temperatura y potencia de GPU**: los campos de IORegistry salen en
  0; no hay telemetría fiable. No se puede confirmar boost ni throttling.
- **Firefox WebRender**: 20 `gpuRestart` entre el 30/11 y el 6/12, todos
  `Firefox GPU Help`, canal `0 GFX`. La ruta GL escribe en `0x400004000` y
  provoca un fallo de protección VM; macOS reinicia el motor. Es el problema
  P0 abierto. Roblox y Metal no lo reprodujeron en la prueba de 90 s.
- **Suspensión**: no implementada; la transición gráfica no está resuelta.
- **Audio HDMI/DP**: no implementado.
- **VBIOS**: sin `ATY,bin_image` el panel interno puede quedar negro. Es
  firmware AMD y se genera localmente.

## Dónde mirar

- Fuente: [`src/RembrandtGfx`](../src/RembrandtGfx).
- Base: [RLuf/hackintosh-radeon-610m-sequoia](https://github.com/RLuf/hackintosh-radeon-610m-sequoia).
- Boot args y flujo: [ARCHITECTURE.md](ARCHITECTURE.md).

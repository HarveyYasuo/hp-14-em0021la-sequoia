# Compatibilidad

Estado de la EFI **v98.6 + Bluetooth A4.1** en el HP 14-em0021la con macOS
Sequoia 15.8.3 (24H241). Solo se marca **Funcional** lo que tiene prueba física
en este equipo. Lo demás se indica como límite, no como fallo genérico.

## Gráficos

| Componente | Evidencia | Estado | Límite |
| --- | --- | --- | --- |
| Arranque y escritorio | Arranque físico, Metal publicado | **Funcional** | — |
| GPU / Metal | `AMDRadeonX6000_AMDNavi23GraphicsAccelerator`, Metal `Supported` | **Funcional** | Identidad `RX 6600` simulada; el silicio es 610M. |
| VRAM / UMA | 512 MB de carve-out + 6 GB GART; Roblox usó 473 MiB sin eviction | **Funcional** | `system_profiler` muestra 256 MB: es un reporte inconsistente. |
| Panel interno | 1920×1080, GOP + RembrandtGfx | **Funcional** | 59,983 Hz: el máximo visible es 60 FPS. |
| Safari / Metal | XOR de iconos y colores validado | **Funcional** | — |
| Firefox WebRender | 20 `gpuRestart` entre el 30/11 y el 6/12, todos `Firefox GPU Help`, canal `0 GFX` | **Inestable (P0 abierto)** | La ruta GL escribe en `0x400004000` y provoca reset. |
| Roblox | 90 s: GPU 19–46 %, 0 reinicios | **Funcional** | 60 FPS por el panel, no por la GPU. |
| Clocks / temperatura GPU | Campos de IORegistry en 0 | **No expuesto** | No se puede confirmar boost ni throttling. |
| HDMI vídeo | Sin prueba física | **Pendiente** | — |
| Audio HDMI/DP | Sin `AppleHDAHDMI_DPDriver` instanciado | **No implementado** | — |

## Conectividad

| Componente | Evidencia | Estado | Límite |
| --- | --- | --- | --- |
| Wi-Fi RTL8852BE | `10ec:b85b`, `AirPort_RTW89 0.7.1`, 5 GHz confirmado por el usuario | **Funcional** | Requiere los dos kexts Apple locales; 802.11ax/AWDL sin validar. |
| Ethernet RTL8153 | `en1`, 1000baseT full-duplex, `AppleUSBECMData` | **Funcional** | — |
| Bluetooth RTL8852BE | `0bda:b85d`, `State: On`, `THIRD_PARTY_DONGLE`, firmware `v64888 c4732`, LMP 5.2 | **Funcional (falta enlace real)** | On/Off y BLE verificados; falta emparejar un HID/audio. |
| AirDrop / Handoff | Dependen de AWDL e iCloud | **No funcional en esta configuración** | Bluetooth ya está operativo. |
| Universal Control / Sidecar | Dependen de Continuity | **No funcional** | — |
| Find My | Sin iCloud configurado | **Pendiente** | — |

## Entrada, audio y cámara

| Componente | Evidencia | Estado | Límite |
| --- | --- | --- | --- |
| Teclado interno | HPQ8001 PS/2, VoodooPS2 2.3.7 | **Funcional** | Teclas Fn confirmadas. |
| Touchpad ELAN07B8 | VoodooI2C 2.9.1, VoodooInput, modo polling | **Funcional** | Gestos y panel de Trackpad validados. |
| Altavoces internos | HDA `1022:15e3`, codec `10ec:0236`, AppleALC 1.9.8, layout 55 | **Funcional** | La salida se etiqueta «Headphones»; el jack no se probó. |
| Micrófono | Detectado 2 canales, 44.1 kHz | **Pendiente** | Sin prueba de captura. |
| Auriculares | Conmutación de jack sin validar | **Pendiente** | — |
| Cámara HP True Vision | `05c8:0445`, `UVCService=0` | **No funcional** | Enumerada, sin captura acreditada. |

## Almacenamiento, energía y estabilidad

| Componente | Evidencia | Estado | Límite |
| --- | --- | --- | --- |
| NVMe BC901 | x2 8 GT/s, TRIM, SMART `Verified`, NVMeFix 1.1.3 | **Funcional** | — |
| Batería | 82 ciclos, condición `Normal`, 100 % | **Funcional** | — |
| Cargador 60 W | AC conectado | **Funcional** | — |
| USB | Tres XHCI `1503/1504/1505` | **Funcional** | — |
| Reposo C1/C2 | `MendocinoPowerManagement` 0.4.2, modo C2 SystemIO | **Funcional** | Los contadores no son residencia física. |
| Tctl | `MendocinoTelemetry` + VirtualSMC `TC0E` | **Funcional** | Solo CPU; sin sensores por núcleo/GPU. |
| Ventilador | Control autónomo del firmware | **Parcial** | Sin RPM ni control desde macOS. |
| Suspensión S3/S0ix | 0 ciclos de sueño; transición gráfica no implementada | **No implementada** | No la uses como portátil de viaje. |
| Apagado / reinicio | Operativo en uso reciente | **Funcional (con historial)** | Cuatro `shutdown_stall` históricos el 6/12. |
| Pánicos | Sin `.panic` recientes | **Sin pánicos observados** | No descarta la inestabilidad GL. |

## Servicios nativos

| Servicio | Estado | Observación |
| --- | --- | --- |
| SIP / authenticated root | **Funcional** | Ambos habilitados. |
| Gatekeeper | **Funcional** | Evaluación activa. |
| FileVault | **No configurado** | Decisión del usuario, no fallo del port. |
| Time Machine | **No configurado** | Sin destinos. |
| iCloud / App Store | **Pendiente** | Requiere SMBIOS propio y cuenta. |
| Arranque dual Windows | **Funcional (no revalidado)** | Particiones presentes. |

## Cómo se midió

- `system_profiler SPDisplaysDataType SPBluetoothDataType SPAirPortDataType SPNetworkDataType SPPowerDataType SPNVMeDataType`
- `ioreg -c AMDRadeonX6000_AMDNavi23GraphicsAccelerator` (`PerformanceStatistics`)
- `kmutil showloaded`, `csrutil status`, `pmset -g assertions`
- Benchmark Metal propio (FMA y copia vectorial) y 90 s de Roblox.
- Registros `/Library/Logs/DiagnosticReports` para `gpuRestart` y
  `shutdown_stall`.

## Lo que no se afirma

- Que la GPU use el 100 % de su potencial: no hay telemetría de clocks.
- Que el Wi-Fi alcance 802.11ax o el ancho de banda del chip.
- Que el Bluetooth empareje un dispositivo real: falta esa prueba.
- Que la suspensión funcione.
- Que el audio HDMI/DP o la cámara funcionen.

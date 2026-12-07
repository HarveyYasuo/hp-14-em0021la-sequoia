# Audio, energía y sensores

## Audio

| Dato | Valor |
| --- | --- |
| HDA | AMD `1022:15e3` |
| Codec | Realtek `10ec:0236` |
| Kext | AppleALC 1.9.8 |
| Layout | `alcid=55` |
| Resultado | Altavoces internos audibles; salida estéreo 44,1 kHz |

- La salida interna se etiqueta «Headphones»; el jack físico no se probó.
- El micrófono se detecta (2 canales, 44,1 kHz), pero no hay prueba de captura.
- El audio HDMI/DP **no está implementado**: no hay `AppleHDAHDMI_DPDriver`
  instanciado.

Si el audio deja de sonar tras una actualización, comprueba:

```bash
kmutil showloaded | grep -i applealc
system_profiler SPAudioDataType
```

y que `boot-args` conserva `alcid=55`.

## Batería y carga

- `SMCBatteryManager` 1.3.8 + `SSDT-EC-USBX-HP`.
- 82 ciclos, condición `Normal`, 100 % en la última lectura.
- Cargador de 60 W reconocido.

## Reposo de CPU (C1/C2)

`MendocinoPowerManagement` 0.4.2 implementa el ABI `pmDispatch` de XNU:

- C1 por MWAIT, validado.
- C2 SystemIO opt-in con `-rmbpmidle-c2`, validado con fallback a C1/HLT.
- C3 deshabilitado.
- Los contadores internos miden la ruta del callback, **no** residencia física
  del silicio.

## CPPC/EPP

- El backend es CPPC por MSR (`CPUID.80000008:EBX[27]`).
- `-rmbcppc-epp` habilita la consulta/perfiles manuales.
- La escritura se rechaza si no hay cobertura 8/8, CPU/APIC únicos o
  `CPPC_ENABLE` ya activo.
- No se aplica una política automática al arrancar.
- El efecto energético completo sigue sin validación.

## Tctl y ventilador

- `MendocinoTelemetry` lee Tctl por MMIO (BAR5) y publica `TC0E` en VirtualSMC.
- Solo CPU; no hay sensores por núcleo, GPU ni potencia.
- El ventilador lo controla el firmware. macOS enumera `FAN0`, pero no se
  demostró un actuador controlable ni RPM.

## Suspensión

**No implementada.** `pmset` puede mostrar `sleep 1`, pero no hay ciclos de
sueño S3/S0ix y la transición gráfica no está resuelta. No uses el equipo como
portátil de viaje esperando suspensión.

## Nota sobre APFS

Si aparece un bucle de `apfsd`/`tccd`/`sandboxd` con actividad excesiva, el
autor documentó una corrección **fuera** de este kext: deshabilitar la
desfragmentación automática del volumen afectado. No es una modificación de la
EFI ni del driver; no se automatiza aquí.

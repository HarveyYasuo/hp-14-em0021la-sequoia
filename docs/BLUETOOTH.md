# Bluetooth — RTL8852BE (A4.1)

## Hardware

- Chip: Realtek RTL8852BE, función Bluetooth `0bda:b85d`.
- Transporte real: USB (la etiqueta `Transport: UART` de `system_profiler` es
  cosmética, heredada de BlueToolFixup).
- Wi-Fi del mismo chip: `10ec:b85b` (ver [WIFI.md](WIFI.md)).

## Kexts

| Kext | Versión | Función |
| --- | --- | --- |
| `RealtekBluetoothFirmware` | 1.0.2 | Descarga el firmware `rtl8852bu` al controlador. |
| `BlueToolFixup` | 2.7.2 | Corrige la ruta de `bluetoothd` en macOS. |

Orden en `Kernel/Add`: después de Lilu, antes de AppleALC. Ambos están
habilitados en la plantilla.

## NVRAM

La EFI A4.1 escribe en el GUID `7C436110-AB2A-4BBB-A880-FE41995C9F82`:

```
bluetoothExternalDongleFailed   = 00
bluetoothInternalControllerInfo = 0000000000000000000000000000   (14 ceros)
bluetoothHostControllerSwitchBehavior = always
```

También los incluye en `NVRAM/Delete` para que se reescriban en cada arranque.
No cambies estos valores sin una razón: son los que evitaron que `bluetoothd`
tomara la ruta «internal» y entrara en bucle.

## Resultado verificado (2026-12-06)

Tras instalar A4.1 y reiniciar:

```
system_profiler SPBluetoothDataType
  State: On
  Chipset: THIRD_PARTY_DONGLE
  Address: xx:xx:xx:xx:xx:xx      (válida; enmascarada aquí)
  Firmware Version: v64888 c4732
  LMP: 5.2
```

- `bluetoothd` estable, sin `Can't obtain vendorID and productID`.
- Nodo USB `Bluetooth Radio` (sin renombrar), `FirmwareLoaded = Yes`,
  `fw_name = rtl8852bu`.
- Apagado/encendido por API: estado 0 durante 8 s, vuelta a 1 en 1 s,
  conservando dirección y firmware.
- Detección BLE real con CoreBluetooth (periférico a −86/−90 dBm).
- Sin regresiones en Wi-Fi, Ethernet, GPU/Metal ni batería.

## Lo que falta

Emparejar y conectar un dispositivo real (ratón, teclado o auriculares) y
comprobar reconexión; si es audio, A2DP. Es la única prueba pendiente para
cerrar A4 por completo.

Log útil:

```bash
/usr/bin/log show --last 3m --info --debug --style compact \
  --predicate 'process == "bluetoothd"' \
  | grep -iE 'pair|connect|bond|link key|A2DP|HID' | tail -40
```

## Si no arranca

1. Comprueba que `RealtekBluetoothFirmware` y `BlueToolFixup` están cargados:
   `kmutil showloaded | grep -Ei 'BlueTool|Realtek'`.
2. Revisa que el dispositivo USB aparece: `ioreg -p IOUSB -l | grep -i bluetooth`.
3. Verifica la NVRAM: `nvram -p | grep bluetooth`.
4. No añadas `setName` ni renombrados del nodo: A4.1 los eliminó porque rompían
   la ruta de `bluetoothd`.

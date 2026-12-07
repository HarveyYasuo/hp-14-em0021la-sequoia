# Problemas frecuentes

## El panel se queda negro al entrar a macOS

- Falta `ATY,bin_image` o no es el de tu firmware.
- Genera el VBIOS con `scripts/prepare-vbios.sh` y vuelve a ensamblar.
- Prueba `-v` para confirmar que macOS arranca y solo falla la salida.
- No uses `--no-vbios` como configuración final.

## La GPU reinicia con Firefox

Es un problema abierto (P0). No es un fallo de instalación. Evita WebRender
acelerado en Firefox o usa otro navegador hasta que se corrija la ruta GL.
Roblox y Metal no lo reprodujeron en la prueba de 90 s.

## Roblox no pasa de 60 FPS

El panel interno es de 59,983 Hz. No es un límite de la GPU: en la prueba la
GPU estaba al 28 %. Necesitas un monitor externo de mayor refresco para ver
más de 60 FPS.

## No aparece la Wi-Fi

- Faltan `IOSkywalkFamily.kext` y `IO80211FamilyLegacy.kext` (Apple, locales).
- El `Block` de `IOSkywalkFamily` no debe estar activo sin el reemplazo.
- Revisa el orden: Lilu → IOSkywalk → IO80211 → AMFIPass → AirPort.
- Sin Wi-Fi, usa Ethernet; el RTL8153 funciona.

## El Bluetooth está en Off o Address NULL

- Comprueba que `RealtekBluetoothFirmware` y `BlueToolFixup` cargan.
- Revisa `nvram -p | grep bluetooth` y las tres claves de A4.1.
- No renombres el nodo USB ni añadas `setName`.
- Si el firmware no se descarga, revisa `FirmwareLoaded` y `fw_name`.

## No hay audio

- `alcid=55` debe estar en `boot-args`.
- `kmutil showloaded | grep -i applealc`.
- La salida interna se llama «Headphones»; no es un error.
- El audio HDMI/DP no está implementado.

## El touchpad no responde

- `-vi2c-force-polling` debe estar en `boot-args`.
- Verifica `VoodooI2C`, `VoodooI2CHID`, `VoodooGPIO` y `VoodooInput`.
- El ELAN07B8 se validó en modo polling.

## La batería no aparece

- `SMCBatteryManager` + `SSDT-EC-USBX-HP`.
- Comprueba `system_profiler SPPowerDataType`.
- No actives `ECEnabler` y `SMCBatteryManager` a la vez sin necesidad.

## No suspende

No está implementado. No es un fallo de configuración. No cambies
`hibernatemode` a ciegas.

## OpenCore no arranca

- Secure Boot desactivado.
- USB en modo UEFI.
- `EFI/BOOT/BOOTx64.efi` presente en la ESP.
- Prueba otro puerto y otro USB.

## Error de `ocvalidate`

Ejecuta la versión incluida:

```bash
./tools/ocvalidate dist/EFI/OC/config.plist
```

Debe decir «No issues found». Si falla, revisa el último cambio en
`config.plist`; no reinicies con una config inválida.

## Cómo pedir ayuda

Incluye:

- `sw_vers`, `uname -a`.
- `kmutil showloaded` filtrado por los kexts del port.
- El `config.plist` **saneado** (sin serial/MLB/UUID/ROM).
- El log de OpenCore y las últimas líneas de `log show` del fallo.
- Qué cambiaste desde la última vez que funcionó.

# Recuperación

## Antes de tocar nada

Ten siempre:

1. El USB de instalación con una EFI que arranque.
2. Una copia de `dist/EFI` o de la EFI que funciona.
3. El equipo con batería suficiente o cargador.

`scripts/install-to-esp.sh` renombra la EFI existente a
`EFI.backup-YYYYmmdd-HHMMSS` en la misma ESP. No la borra.

## El equipo no arranca macOS

1. Enciende y entra al menú de arranque del firmware (F9 en HP).
2. Elige el USB.
3. En OpenCore, selecciona el disco interno. Si no aparece, el problema es de
   OpenCore o del firmware, no de macOS.
4. Prueba `-v` para ver dónde se detiene.
5. Prueba `-x` (modo seguro). Si arranca, el fallo está en un kext o en una
   ruta gráfica.

## Pantalla negra tras el arranque

Causa más probable: falta `ATY,bin_image` o no coincide con el firmware.

- Comprueba que `assemble-efi.sh` inyectó el VBIOS:

  ```bash
  python3 - <<'PY'
  import plistlib
  p = plistlib.load(open('dist/EFI/OC/config.plist','rb'))
  dev = 'PciRoot(0x1)/Pci(0x8,0x1)/Pci(0x0,0x0)'
  print('ATY,bin_image bytes:', len(p['DeviceProperties']['Add'][dev].get('ATY,bin_image', b'')))
  PY
  ```
- Regenera el VBIOS desde tu `VFCT` o desde una EFI de respaldo.
- Prueba `--no-vbios` solo como diagnóstico: no esperes imagen interna.

## Cambios recientes

- Si el fallo apareció tras editar `boot-args`, quita el último `rmb*` añadido.
- Si apareció tras activar Wi-Fi, desactiva el `Block` y las cinco entradas
  Wi-Fi, o vuelve a ensamblar sin `--with-wifi`.
- Si apareció tras cambiar SMBIOS, restaura los valores anteriores. No borres
  la NVRAM a ciegas.

## Restaurar la EFI anterior

En macOS, con la ESP montada:

```bash
ls /Volumes/EFI
# Verás EFI y EFI.backup-...
mv /Volumes/EFI/EFI /Volumes/EFI/EFI.roto
mv /Volumes/EFI/EFI.backup-YYYYmmdd-HHMMSS /Volumes/EFI/EFI
```

Si no puedes entrar a macOS, hazlo desde otro Mac o desde un Linux live.

## OpenCore no aparece

- Secure Boot del firmware debe estar desactivado.
- La ESP debe ser FAT32 y contener `EFI/BOOT/BOOTx64.efi`.
- El USB debe estar en modo UEFI, no legacy/CSM.
- Prueba otro puerto USB.

## NVRAM

No borres la NVRAM como primer recurso. Contiene las claves de Bluetooth y la
selección de arranque. Si necesitas limpiarla, hazlo después de tener una EFI
de respaldo y anota los valores que había.

## Validar antes de reiniciar

```bash
./scripts/verify.sh
plutil -lint dist/EFI/OC/config.plist
./tools/ocvalidate dist/EFI/OC/config.plist
```

## Si nada funciona

Conserva la EFI, el `config.plist` y el log de OpenCore
(`opencore-*.txt` si activas `Misc/Debug/Target` con escritura a archivo). Con
esos tres archivos se puede diagnosticar sin adivinar.

# Arquitectura

## Flujo de arranque

```
Firmware UEFI (HP)
  └─ OpenCore 1.0.8 (EFI/OC/OpenCore.efi)
       ├─ ACPI: SSDT-CPUR-FZ, SSDT-EC-USBX, SSDT-RTC0
       ├─ Drivers: OpenRuntime, OpenHfsPlus
       ├─ DeviceProperties: device-id 0x73ff + model + ATY,bin_image
       └─ Kexts (orden de Kernel/Add)
            Lilu
            MendocinoPowerManagement   (reposo C1/C2, CPPC/EPP)
            [stack Wi-Fi legacy]       (IOSkywalkFamily, IO80211FamilyLegacy, AMFIPass, AirPort_RTW89)
            RealtekBluetoothFirmware
            BlueToolFixup
            AppleALC
            MendocinoTelemetry
            VirtualSMC
            AppleMCEReporterDisabler
            NVMeFix
            SMCBatteryManager
            VoodooPS2Controller (+ Keyboard)
            VoodooI2C (+ Services/GPIO/Input), VoodooI2CHID
            RembrandtGfx               (GPU)
            RTL8153-ECM-Override       (Ethernet)
```

## Piezas de la EFI

| Ruta | Papel |
| --- | --- |
| `EFI/BOOT/BOOTx64.efi` | Carga inicial de OpenCore. |
| `EFI/OC/OpenCore.efi` | Núcleo de OpenCore. |
| `EFI/OC/ACPI/*.aml` | Tablas ACPI compiladas. Las fuentes están en `acpi/`. |
| `EFI/OC/Drivers/OpenRuntime.efi` | Servicios de runtime (NVRAM, memoria). |
| `EFI/OC/Drivers/OpenHfsPlus.efi` | Lectura HFS+ para el instalador. |
| `EFI/OC/Kexts/*.kext` | Controladores. |
| `EFI/OC/config.plist` | Configuración. |

## Por qué faltan dos piezas en la plantilla

La plantilla es deliberadamente incompleta en tres puntos que no se pueden
publicar:

1. **VBIOS** (`ATY,bin_image`): firmware AMD. Se inyecta desde
   `local/vbios/ATY,bin_image.rom` al ensamblar.
2. **Kexts Apple** del Wi-Fi legacy: se copian desde `local/apple/` al
   ensamblar con `--with-wifi`.
3. **SMBIOS**: los valores personales se escriben con `set-smbios.sh` sobre
   `dist/`, que no se versiona.

`scripts/assemble-efi.sh` produce una EFI coherente: activa o desactiva el
bloque Wi-Fi completo y valida el resultado con `ocvalidate`.

## Argumentos de arranque

La plantilla usa:

```
-v keepsyms=1 debug=0x100 msgbuf=4194304 \
rmbstage=3 -rmbfbstubs -rmbirqauto -rmbgopfb -rmbpcalloc7e -rmbagdc \
-rmbgopflip -rmbgoplinear -rmbgopcensus -rmbsmuclk -rmbxor0 \
-rmbvblanksync -rmbsmuifprobe alcid=55 -rmbvblankretry -rmbvblanklead \
-vi2c-force-polling -rmbthermalmmio -rmbpmidle-c2 -rmbcppc-epp \
-rmbvcnpsptest -rmbvcnbackend -rmbvcnvt
```

- `rmb*`: opciones de RembrandtGfx (etapa 3, GOP framebuffer, VBlank,
  telemetría, reposo C2, CPPC/EPP, VCN experimental).
- `alcid=55`: layout de audio del HP.
- `-vi2c-force-polling`: touchpad ELAN en polling.
- `-v keepsyms=1 debug=0x100`: diagnóstico. Puedes quitarlos cuando el equipo
  sea estable.

No cambies varios `rmb*` a la vez: cada uno altera una ruta distinta y hace
imposible atribuir una regresión.

## Seguridad

- SIP y authenticated root permanecen **habilitados**.
- `SecureBootModel=Disabled` en OpenCore; el firmware no valida la EFI.
- `AMFIPass` solo se activa con el stack Wi-Fi legacy; sin Wi-Fi queda
  desactivado.
- `Kernel/Block` excluye `com.apple.iokit.IOSkywalkFamily` **solo** cuando se
  inyecta el reemplazo legacy. Si lo dejas activo sin el kext, puedes romper
  la red.

## Principios de diseño

1. **No publicar** binarios de Apple, firmware OEM, seriales ni credenciales.
2. **Reproducir** la EFI desde fuentes locales verificables.
3. **Separar** la base GPU (RLuf/caoshiyuan) de la integración propia.
4. **No afirmar** nada sin prueba física; lo no probado se marca como límite.
5. **Conservar** una recuperación: USB, EFI de respaldo y `ocvalidate`.

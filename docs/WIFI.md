# Wi-Fi — RTL8852BE (stack legacy)

## Situación

El RTL8852BE (`10ec:b85b`) funciona con **AirPort_RTW89 0.7.1**, pero ese
driver necesita el stack Wi-Fi antiguo de Apple, que Sequoia ya no expone como
kexts independientes. La EFI inyecta dos binarios de Apple y una excepción
AMFI:

| Componente | Versión | Origen |
| --- | --- | --- |
| `IOSkywalkFamily.kext` | 1.0 (paquete 1.2.0) | Apple, donante local |
| `IO80211FamilyLegacy.kext` | 12.0 / 1200.12.2b1 | Apple, donante local |
| `AMFIPass.kext` | 1.4.1 | dhinakg |
| `AirPort_RTW89.kext` + `AirPortRTW89Front.kext` | 0.7.1 | FranciumOS-org |

Además, `Kernel/Block` excluye el `com.apple.iokit.IOSkywalkFamily` nativo:

```
Identifier: com.apple.iokit.IOSkywalkFamily
Strategy:   Exclude
Arch:       x86_64
MinKernel:  24.0.0
MaxKernel:  24.99.99
```

## Lo que no se publica

`IOSkywalkFamily` y `IO80211FamilyLegacy` son binarios de Apple. No están en el
repositorio. Se copian desde un donante que el usuario posea:

```bash
./scripts/extract-apple-kexts.sh --from /ruta/al/donante
./scripts/assemble-efi.sh --with-wifi
```

Hashes validados de los binarios:

```
IOSkywalkFamily      0484ecd97d1bdb8759aef72661c196cda4309697eea1945a4a3c4d5e6d7e5e5b
IO80211FamilyLegacy  ac2dc15b77f8eaf97b71b34c5d0e1b59f862bfeac618396449306e1837e73894
```

En un macOS moderno, `IOSkywalkFamily.kext` puede ser un stub sin binario (el
código vive en la kernel collection). El script lo detecta y avisa; necesitas
el paquete legacy completo.

## Orden y activación

El orden en `Kernel/Add` importa:

```
Lilu
MendocinoPowerManagement
IOSkywalkFamily
IO80211FamilyLegacy
AMFIPass
AirPort_RTW89
AirPort_RTW89/.../AirPortRTW89Front
...
```

Con `--with-wifi`, `assemble-efi.sh`:

1. Copia los dos kexts Apple a `dist/EFI/OC/Kexts/`.
2. Activa las cinco entradas (`IOSkywalk`, `IO80211`, `AMFIPass`, `AirPort`,
   `Front`).
3. Activa el `Block` de `IOSkywalkFamily`.

Sin `--with-wifi`, las cinco entradas y el `Block` quedan desactivados. **No
dejes el `Block` activo sin el reemplazo**: puedes romper la red.

## Resultado

- Wi-Fi 5 GHz confirmado por el usuario.
- 2,4 GHz/802.11n observado en la última lectura.
- Ethernet y Wi-Fi coexisten.
- 802.11ax, AWDL y throughput real no están validados.
- AirDrop/Handoff dependen de AWDL e iCloud; no funcionan en esta
  configuración.

## Si no aparece la Wi-Fi

```bash
kmutil showloaded | grep -Ei 'Skywalk|80211|AirPort|AMFI'
ioreg -l | grep -i airport
log show --last 2m --predicate 'process == "kernel"' | grep -iE 'skywalk|80211|rtw89' | tail -30
```

- Si falta `IOSkywalkFamily` o `IO80211FamilyLegacy`, el `Block` no debe estar
  activo.
- Si `AMFIPass` no carga, revisa que Lilu esté primero.
- No mezcles versiones de los dos kexts Apple: usa el par validado.

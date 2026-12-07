# Componentes de terceros

Cada kext conserva la licencia de su autor. Los textos completos están en
[`LICENSES/`](LICENSES/). Esta tabla es un mapa, no sustituye a la licencia.

| Componente | Versión | Licencia | Origen | Fuente en el repo |
| --- | --- | --- | --- | --- |
| OpenCorePkg (`OpenCore.efi`, `BOOTx64.efi`, `OpenRuntime.efi`, `OpenHfsPlus.efi`, `ocvalidate`) | 1.0.8 | BSD-3-Clause | acidanthera/OpenCorePkg | No (binarios oficiales) |
| Lilu | 1.7.2 | BSD-3-Clause | acidanthera/Lilu | No |
| VirtualSMC | 1.3.8 | BSD-3-Clause | acidanthera/VirtualSMC | No |
| SMCBatteryManager | 1.3.8 | BSD-3-Clause | acidanthera/VirtualSMC | No |
| AppleALC | 1.9.8 | BSD-3-Clause | acidanthera/AppleALC | No |
| NVMeFix | 1.1.3 | BSD-3-Clause | acidanthera/NVMeFix | No |
| VoodooPS2Controller | 2.3.7 | GPL-2.0 | acidanthera/VoodooPS2 | No |
| BlueToolFixup | 2.7.2 | GPL-2.0 | acidanthera/BrcmPatchRAM | No |
| VoodooI2C | 2.9.1 | GPL-3.0 | VoodooI2C/VoodooI2C | No |
| VoodooI2CHID | 1.0 | GPL-3.0 | VoodooI2C/VoodooI2C | No |
| VoodooInput (incluido) | 1.1.6 | GPL-2.0 | acidanthera/VoodooInput | No |
| AirPort_RTW89 (+ Front) | 0.7.1 | GPL-2.0 | FranciumOS-org/AirPort_RTW89 | No |
| AMFIPass | 1.4.1 | MIT (según el autor) | dhinakg | No |
| USBToolBox | 1.2.0 | MIT (según el autor) | USBToolBox/kext | No |
| UTBDefault | 1.0 | MIT (según el autor) | USBToolBox/kext | No |
| ECEnabler | 1.0.6 | MIT (según el autor) | 1Revenger1/ECEnabler | No |
| AppleMCEReporterDisabler | 1.2 | No declarada | xlnc | No |
| RealtekBluetoothFirmware | 1.0.2 | GPL-2.0-or-later | thegwchr | No |
| RTL8153-ECM-Override | 1.0.0 | Derivado de OCLP (BSD-4-Clause) | dortania/OpenCore-Legacy-Patcher | Plist propio |
| RembrandtGfx | 0.1.0 | GPL-2.0 | RLuf + este repo | **Sí** (`src/RembrandtGfx`) |
| MendocinoPowerManagement | 0.4.2 | GPL-2.0 | este repo | **Sí** (`src/MendocinoPowerManagement`) |
| MendocinoTelemetry | 0.1.1 | GPL-2.0 | este repo | **Sí** (`src/MendocinoTelemetry`) |
| USBMap-HP-XHC1 | 1.1 | Datos generados | este repo | Plist |

## Notas

- **AMFIPass, USBToolBox/UTBDefault y ECEnabler**: sus repositorios no incluyen
  un archivo `LICENSE` en la raíz. Se mantienen porque son componentes
  estándar y se atribuyen a sus autores; si el autor publica una licencia
  distinta, prevalece la suya. El texto MIT de referencia está en
  [`LICENSES/MIT.txt`](LICENSES/MIT.txt).
- **AppleMCEReporterDisabler**: kext sin ejecutable, solo `Info.plist`. No se
  encontró una licencia explícita; se incluye como configuración de datos.
- **`RembrandtGfx`**: GPL-2.0. La fuente incluida es la instantánea v98.6 que
  corresponde al binario de la EFI. Contiene firmware de `linux-firmware`
  amparado por `LICENSES/AMDGPU-firmware-license.txt`.
- **AirPort_RTW89**: el kext incluye sus propios avisos en
  `Contents/Resources/` (GPL-2.0, licencia de firmware rtlwifi y Lilu).
- **OpenCore**: se usan los binarios oficiales 1.0.8 (build DEBUG) y
  `ocvalidate` 1.0.8.

Si redistribuyes una EFI ensamblada, conserva `LICENSES/` y este archivo.

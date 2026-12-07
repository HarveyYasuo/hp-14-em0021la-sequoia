# Hardware

## Identificación

| Pieza | ID / modelo |
| --- | --- |
| Portátil | HP 14-em0021la |
| CPU | AMD Ryzen 5 7520U, Family 17h modelo A0h, 4C/8T |
| iGPU | `1002:1506` Radeon 610M (Mendocino, RDNA2) |
| RAM | 16 GB LPDDR5-5500, 2 × 8 GB Hynix H58G66AK6BX070N |
| NVMe | SK hynix BC901 512 GB |
| Panel | 1920×1080, 59,983 Hz |
| Wi-Fi | `10ec:b85b` RTL8852BE |
| Bluetooth | `0bda:b85d` RTL8852BE BT |
| Ethernet | RTL8153 USB, `1000baseT` |
| Audio | HDA `1022:15e3`, codec `10ec:0236` |
| Touchpad | ELAN07B8 (I2C HID) |
| Teclado | HPQ8001 (PS/2) |
| Cámara | `05c8:0445` HP True Vision |
| USB | 3 × XHCI (`1503`, `1504`, `1505`) |

## ACPI

La EFI usa:

| SSDT | Fuente | Papel |
| --- | --- | --- |
| `SSDT-CPUR-FZ-HP-v18.aml` | `acpi/SSDT-CPUR-FZ-HP-v18.dsl` | Objetos de CPU para XNU; base de RLuf adaptada. |
| `SSDT-EC-USBX-HP.aml` | `acpi/SSDT-EC-USBX-HP.dsl` | EC falso y límites USB. |
| `SSDT-RTC0-HP.aml` | `acpi/SSDT-RTC0-HP.dsl` | RTC0 para macOS. |
| `SSDT-CPUR-HP.aml` | `acpi/SSDT-CPUR-HP.dsl` | Variante conservada, no habilitada. |

No se incluyen volcados ACPI OEM ni tablas del firmware. Las fuentes `.dsl`
son las que genera el proyecto y se compilan con `iasl`.

## Notas

- Los 16 GB son reales (`hw.memsize`); `hw.physmem` puede mostrar 2 GB por un
  límite histórico de esa interfaz de XNU.
- El carve-out UMA de la GPU es de 512 MB; el reporte de `system_profiler`
  (256 MB) es inconsistente. Ver [GPU.md](GPU.md).
- El ventilador lo controla el firmware. No hay control ni RPM desde macOS.
- La cámara se enumera pero no captura (ver [COMPATIBILITY.md](../COMPATIBILITY.md)).

/*
 * SSDT-RTC0-HP: RTC falso para HP que oculta el RTC real (PNP0B00) via _STA.
 *
 * Evidencia: en esta HP el RTC real (\_SB.PCI0.LPC0.RTC) tiene
 *   Method (_STA) { If (STSL == One) { Return (0x0F) } Else { Return (Zero) } }
 * y STSL (campo NVS del firmware) es distinto de 1, por lo que Windows
 * tampoco enumera ACPI\PNP0B00. macOS necesita un RTC PNP0B00 funcional.
 *
 * Este SSDT crea RTC0 (PNP0B00, IO 0x70-0x71) solo cuando el OS es Darwin,
 * asi Windows sigue sin ver un segundo RTC.
 */
DefinitionBlock ("", "SSDT", 2, "ACDT", "Rtchp", 0x00000000)
{
    External (_SB_.PCI0.LPC0, DeviceObj)

    Scope (\_SB.PCI0.LPC0)
    {
        Device (RTC0)
        {
            Name (_HID, EisaId ("PNP0B00"))  // _HID: AT Real-Time Clock
            Name (_UID, Zero)                // _UID: Unique ID

            Method (_STA, 0, NotSerialized)  // _STA: Status
            {
                If (_OSI ("Darwin"))
                {
                    Return (0x0F)
                }
                Else
                {
                    Return (Zero)
                }
            }

            Name (_CRS, ResourceTemplate ()  // _CRS: Current Resource Settings
            {
                IO (Decode16,
                    0x0070,             // Range Minimum
                    0x0070,             // Range Maximum
                    0x01,               // Alignment
                    0x02,               // Length
                    )
            })
        }
    }
}

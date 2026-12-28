/* SPDX-License-Identifier: AGPL-3.0-or-later
 * pipa0650.asl -- the device ACPI\PIPA0650 that Adreno650.inf binds to: no interrupt, one memory range (the frame buffer of the UEFI,
 * 1800x2880, 32 bit).  The UEFI installs the compiled table at start.  iasl -tc pipa0650.asl */
DefinitionBlock ("", "SSDT", 2, "PIPA  ", "PIPAGPU0", 0x00000001)
{
    Scope (\_SB)
    {
        Device (PGPU)
        {
            Name (_HID, "PIPA0650")
            Name (_UID, 0)
            Name (_STA, 0x0F)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x9C000000, 0x02400000)
            })
        }
    }
}

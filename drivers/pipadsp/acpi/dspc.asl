/*
 * dspc.asl -- SSDT-PIPADSP0-01 (its own counter for the PIPADSP0 name): node \_SB.DSPC, _HID PIPA0008, for
 * pipadsp 0.1.0.3. It declares NO resources (no _CRS, Interrupt, _DEP): the mode 1 addresses (SMEM 0x80900000, TCSR mutex 0x01F43000,
 * GR0 apps SMMU 0x15000000) are mapped by the driver itself, read-only, like pbl0/pipaaw do with GCC/TLMM; IPCC (INTID 261) will appear here
 * only together with modes 2+ in a separate revision. Installation options -- as for SSDT-PIPAAUD0-01: (a) DXE, (b) a graft into the DSDT.
 */
DefinitionBlock ("", "SSDT", 2, "PIPA", "PIPADSP0", 0x00000001)
{
    External (\_SB, DeviceObj)

    Scope (\_SB)
    {
        Device (DSPC)
        {
            Name (_HID, "PIPA0008")
            Name (_UID, Zero)
            Method (_STA, 0, NotSerialized)
            {
                Return (0x0F)
            }
        }
    }
}

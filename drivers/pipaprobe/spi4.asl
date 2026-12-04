// SPDX-License-Identifier: MIT
/*
 * spi4.asl - SPI4 node (QUP wrap0 SE4, 0x990000) for qcspi8250 (ACPI\QCOM250F).
 * Like touch.asl, but _DEP = { PRB0, QGP0 }: SPI4 starts after our driver,
 * which enables the clocks and pins (PRB0), and after GPI DMA (QGP0). No PEP0/MMU0.
 * IRQ: GIC SPI 0x25D + 32 = 0x27D (live DT spi@990000).
 */
DefinitionBlock ("", "SSDT", 2, "PIPA  ", "SPI4    ", 0x00000001)
{
    External (\_SB_.PRB0, DeviceObj)
    External (\_SB_.QGP0, DeviceObj)
    External (\_SB_.PSUB, UnknownObj)

    Scope (\_SB)
    {
        Device (SPI4)
        {
            Name (_HID, "QCOM250F")
            Alias (\_SB.PSUB, _SUB)
            Name (_UID, 0x04)
            Name (_DEP, Package (0x02)
            {
                \_SB.PRB0,
                \_SB.QGP0
            })
            Name (_CCA, Zero)
            Method (_CRS, 0, NotSerialized)
            {
                Name (RBUF, ResourceTemplate ()
                {
                    Memory32Fixed (ReadWrite, 0x00990000, 0x00004000)
                    Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive, ,, ) { 0x0000027D }
                })
                Return (RBUF)
            }
        }
    }
}

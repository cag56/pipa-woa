/*
 * amps.asl (SSDT-PIPAAUD0-01, acpi/NUMBERING.md) -- \_SB.AMPS: 4x AW88261 smart amplifiers (probe only) for pipaaw.sys, HID PIPA0007.
 *
 * Same pattern as pbl0.asl (PIPA0005): one node, the driver talks to the GENI serial engines directly (FIFO, polling).
 *   QUP0 SE1 = Linux i2c1 @0x00984000 (sm8250.dtsi:1406), amps 0x36 (PR) + 0x37 (SL)
 *   QUP0 SE3 = Linux i2c3 @0x0098C000 (sm8250.dtsi:1513), amps 0x34 (PL) + 0x35 (SR)
 *   (sm8250-xiaomi-pipa.dts:748-831)
 * Resources
 *   - Only the two SE windows.  GCC pages 0x117000/0x123000/0x152000 are already in PRB0's _CRS (dsdt v28 :5155-5163)
 *     -> mapped by the driver without claiming (same rule as pbl0.asl), TLMM pages likewise.
 *   - NO Interrupt (GIC SPI 602/604 = GSIV 0x27A/0x27C would be the SE IRQs; driver polls).  Amp INT pins 7/92/129/67
 *     are only read.  NO GpioIo: no GPIO controller driver owns TLMM in our DSDT (GIO0 _STA Zero).
 *   - NO _DEP (project lesson: a _DEP on a node without a started driver blocks the device forever).  No PoFx.
 * Checked: no other node of acpitabl-v28-bt.dat uses 0x00984000 / 0x0098C000 / PIPA0007.
 * IDs: 0001 PRB0, 0002 PEP0, 0003 GPU0, 0004 CFSA, 0005 PBL0, 0006 proposed KBD0 -> 0007 = this.
 *
 * Delivery, two variants (as SSDT-PIPADOD0-01):
 *   (a) SSDT installed by a UEFI DXE at ReadyToBoot (PipaDodSsdtDxe pattern) -> nothing written to disk;
 *   (b) Scope(\_SB){Device(AMPS)} appended to DSDT-28 with the same ASL graft tool as pbl0.asl.
 * Standalone check:     iasl -tc amps.asl   (iasl 20230628 on pipa: 0 errors)
 */
DefinitionBlock ("", "SSDT", 2, "PIPA  ", "PIPAAUD0", 0x00000001)
{
    Scope (\_SB)
    {
        Device (AMPS)
        {
            Name (_HID, "PIPA0007")
            Name (_UID, Zero)
            Name (_CCA, Zero)                       // FIFO only, no DMA
            Method (_STA, 0, NotSerialized)
            {
                Return (0x0F)
            }
            Method (_CRS, 0, NotSerialized)
            {
                Name (RBUF, ResourceTemplate ()
                {
                    Memory32Fixed (ReadWrite, 0x00984000, 0x00004000, )   // QUP0 SE1 (i2c1)
                    Memory32Fixed (ReadWrite, 0x0098C000, 0x00004000, )   // QUP0 SE3 (i2c3)
                })
                Return (RBUF)
            }
        }
    }
}

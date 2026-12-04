/*
 * pbl0.asl -- \_SB.PBL0: pipa backlight (KTZ8866 @ I2C 0x11 on QUP1 SE3 = Linux i2c11) for pipabl.sys.
 *
 * What the node is for
 *   pipabl.sys (KMDF, ../driver/pipabl) binds to ACPI\PIPA0005 and drives the GENI serial engine of i2c11
 *   DIRECTLY in FIFO/polling mode (same pattern as the touch driver on SE4: own GCC vote + own GENI code).
 *   No Qualcomm qci2c, no SpbCx, no PEP involvement.
 *
 * Hardware facts (Linux master fe6ff8d5d675, ../linux/):
 *   - i2c11: reg <0x00a8c000 0x4000>, interrupts <GIC_SPI 356 LEVEL_HIGH>, clock GCC_QUPV3_WRAP1_S3_CLK
 *     (sm8250.dtsi:1938-1959).  GSIV would be 356 + 32 = 388 = 0x184 (NOT used: the driver polls).
 *   - Downstream pipa DTB: i2c@a8c000 interrupts <0 0x164 4> (0x164 = 356), ktz8866@11 (pipa.dts:33826-33968).
 *   - Qualcomm UEFI DisplayDxe of pipa opens I2C_INSTANCE_012 (= 1-based SE #12 = QUP1 SE3) at 400 kHz, slave 0x11
 *     (DisplayDxe.efi 0x25524-0x2554c, config @0x3c540) [fact: disassembly; instance numbering 1-based -- guess,
 *     consistent with Silicium DSDT IC10 _UID 0x0A @ 0xA84000 = Linux i2c9].
 *
 * Resources
 *   - ONLY the SE11 window is declared.  GCC (0x152008 vote, 0x118000/0x123000 CBCRs) and TLMM pages are mapped by
 *     the driver with MmMapIoSpaceEx without claiming them, exactly like pipapep / the touch driver do for TLMM:
 *     the touch node PRB0 already lists GCC pages 0x117000/0x123000/0x152000 in its _CRS, and a second Memory32Fixed
 *     on the same page could make the PnP arbiter fail one of the two devices (Code 12) [guess -> avoid].
 *   - NO Interrupt: polling only (transfers are 2-3 bytes, < 0.3 ms at 100 kHz).  Nobody enables GIC SPI 356.
 *   - NO _DEP: the project lesson -- a _DEP target without a started driver blocks the device forever.  This
 *     device does not need PEP: it never registers with PoFx (no S0-idle), so pipapep never sees it.
 *
 * IDs: PIPA0001 = touch (PRB0), PIPA0002 = pipapep (PEP0), PIPA0005 = this (0003 and 0004 are taken by GPU0 and CFSA in the DSDT).  4+4 ID -> plain string (not EisaId).
 *
 * GRAFT (an ASL graft tool, not part of this repository):
 *   the tool compiles this file, strips the header/External wrapper and appends Scope(\_SB) as a top-level chunk.
 *   Before grafting: make sure no other node uses 0x00A8C000 (Silicium pipa DSDT has none [fact: grep pipa.dsl]).
 * Standalone syntax check: iasl -tc pbl0.asl   (iasl 20230628: 0 errors, 0 warnings)
 */
DefinitionBlock ("pbl0.aml", "DSDT", 2, "QCOMM ", "SM8250 ", 3)
{
    Scope (\_SB)
    {
        Device (PBL0)
        {
            Name (_HID, "PIPA0005")
            Name (_UID, Zero)
            Name (_CCA, Zero)                       // no DMA at all (FIFO mode), keep like other QUP nodes
            Method (_STA, 0, NotSerialized)
            {
                Return (0x0F)
            }
            Method (_CRS, 0, NotSerialized)
            {
                Name (RBUF, ResourceTemplate ()
                {
                    // QUP1 SE3 (i2c11) GENI serial engine, sm8250.dtsi:1940
                    Memory32Fixed (ReadWrite, 0x00A8C000, 0x00004000, )
                })
                Return (RBUF)
            }
        }
    }
}

// SPDX-License-Identifier: MIT
/*
 * probe.asl - probe node PRB0 (ACPI\PIPA0001) for pipa.
 * Read-only: GCC (QUP wrap0 + SE4 clocks) and SE4 registers (0x990000).
 * Addresses checked against Linux gcc-sm8250.c (2026-11-08):
 *   wrap_0_m_ahb 0x17004 BIT6, wrap_0_s_ahb 0x17008 BIT7, wrap0_s4 0x174CC BIT14,
 *   wrap0_s4_clk_src CMD 0x174D0 / CFG 0x174D4, wrap0_core 0x23000 BIT8,
 *   wrap0_core_2x 0x23008 BIT9, vote 0x52008. GCC base 0x00100000.
 * Built as an SSDT "container"; a helper script merges the Scope(\_SB) contents into the DSDT.
 */
DefinitionBlock ("", "SSDT", 2, "PIPA  ", "PROBE   ", 0x00000001)
{
    Scope (\_SB)
    {
        Device (PRB0)
        {
            Name (_HID, "PIPA0001")
            Name (_UID, Zero)
            Method (_STA, 0, NotSerialized)
            {
                Return (0x0F)
            }
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadOnly, 0x00117000, 0x00001000)  // GCC: m/s AHB, S4 CBCR, S4 RCG
                Memory32Fixed (ReadOnly, 0x00123000, 0x00001000)  // GCC: core, core_2x CBCR
                Memory32Fixed (ReadOnly, 0x00152000, 0x00001000)  // GCC: vote 0x52008
                Memory32Fixed (ReadOnly, 0x00990000, 0x00001000)  // SE4 GENI (wrap0)
            })
        }
    }
}

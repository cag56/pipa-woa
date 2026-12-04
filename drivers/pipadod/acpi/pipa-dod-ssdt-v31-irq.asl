/*
 * pipa-dod-ssdt-v31-irq.asl -- PLAN ONLY, not installed by any v0.1 image and not used by pipadod v0.1.
 * Same as pipa-dod-ssdt-v31.asl + the MDSS interrupt (GIC SPI 83 = INTID 115 = 0x73, level, active high), Shared:
 * nobody claims INTID 0x73 in DSDT v28 (GPU0 there is a stub, _HID PIPA0003, _STA 0) nor in the UEFI D2 DSDT,
 * but a future GPU0/MDSS node (Qualcomm layout puts 0x73 in GPU0 _CRS) would. Usable only together with a pipadod that registers
 * DxgkDdiInterruptRoutine and acks MDSS_INTR (see research/pipadod-20261201.md, "MDSS IRQ"): with this _CRS and
 * no ISR, a level interrupt that nobody clears is an interrupt storm.
 */
DefinitionBlock ("", "SSDT", 2, "PIPA  ", "PIPADODI", 0x00000031)
{
    Scope (\_SB)
    {
        Device (PDOD)
        {
            Name (_HID, "PIPA0D0D")
            Name (_UID, Zero)
            Name (_STA, 0x0F)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x9C000000, 0x02400000)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Shared, ,, ) { 0x00000073 }
            })
        }
    }
}

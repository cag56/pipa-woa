/*
 * pipa-dod-ssdt-v31.asl -- ACPI "v31": SSDT PIPADOD0 with Device PDOD for pipadod (display-only WDDM driver,
 * KMDOD fork). Variant (a): installed BY THE UEFI DXE PipaDodSsdtDxe at ReadyToBoot (nothing written to disk).
 * Variant (b): the same Scope(\_SB){Device(PDOD)} AML appended to DSDT v28 -> acpitabl-v31-pdod.dat (build-v31.py).
 *
 *   _HID "PIPA0D0D"  -> pipadod.inf ACPI\PIPA0D0D (no _CID: BasicDisplay / msbda never match this node)
 *   _CRS             -> the UEFI GOP frame buffer (cont_splash, reserved memory): 0x9C000000, 0x02400000 (36 MiB)
 *                       = 1800 x 2880 x 4 = 0x013C6800 used, rest is the splash carve-out. Only memory:
 *                       NO GpioIo/GpioInt, NO Interrupt (an interrupt without a DxgkDdiInterruptRoutine would be
 *                       connected by dxgkrnl and never acknowledged; MDSS SPI 83 = INTID 0x73 is unclaimed in DSDT v28
 *                       (GPU0 is a _STA 0 stub) -> see pipa-dod-ssdt-v31-irq.asl, NOT used by v0.1).
 *   _STA 0x0F        -> present, enabled, shown, functioning. No _PSx/_PRx: the panel stays as UEFI left it.
 */
DefinitionBlock ("", "SSDT", 2, "PIPA  ", "PIPADOD0", 0x00000031)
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
            })
        }
    }
}

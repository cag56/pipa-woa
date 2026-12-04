/*
 * pipa-MCFG.asl -- MCFG for Xiaomi Pad 6 (pipa, SM8250), iasl data-table format.
 * Build:  iasl -tc pipa-MCFG.asl   ->  pipa-MCFG.aml  (rename to MCFG.aml for Silicium-ACPI)
 *
 * Only segment 0 (pcie0, QCA6390). Base 0x60000000 = pcie0 "dbi" (= ECAM bus 0 = root port config);
 * ECAM bus 1 = base + (1 << 20) = 0x60100000 = pcie0 "config" region (sm8250.dtsi pcie@1c00000 reg).
 * End bus 0x01 (Surface SC8180X style, pipa DSDT PCI0 bus range 0..1): buses 2..F would decode into
 * 0x60200000+ = IO/MEM window, so they must NOT be in ECAM.
 * Differences vs Silicium Kona/MCFG.aml: no segments 1 (0x40000000) and 2 (0x64000000) -- pcie1/pcie2
 * are disabled on pipa; end bus 0x0F -> 0x01.
 */
[0004]                          Signature : "MCFG"    [Memory Mapped Configuration Table]
[0004]                       Table Length : 00000000
[0001]                           Revision : 01
[0001]                           Checksum : 00
[0006]                             Oem ID : "QCOM  "
[0008]                       Oem Table ID : "QCOMEDK2"
[0004]                       Oem Revision : 00008250
[0004]                    Asl Compiler ID : "QCOM"
[0004]              Asl Compiler Revision : 00000001

[0008]                           Reserved : 0000000000000000

[0008]                       Base Address : 0000000060000000
[0002]               Segment Group Number : 0000
[0001]                   Start Bus Number : 00
[0001]                     End Bus Number : 01
[0004]                           Reserved : 00000000

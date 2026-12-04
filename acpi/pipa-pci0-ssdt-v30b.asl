/*
 * pipa-pci0-ssdt-v30b.asl -- ACPI "v30b" (= v30 with _OSC CTRL &= 0; fallback image D3f-win-D2-osc0, r7) for PCIe0 (QCA6390): SSDT PIPAPCI0 installed BY THE UEFI DXE (variant D3f,
 * PipaPcieDxe r6, embedded as mPipaPci0Ssdt). NOT for acpitabl.dat (stays v28, b1158299...).
 * v30 = v29 + link-keep-alive power rules (design rule: the link must stay up, also in Modern Standby):
 *   - NO _PR0/_PR3/_PS0/_PS3/_ON/_OFF/PowerResource anywhere: ACPI gives Windows no way to remove power,
 *     assert PERST# or reach D3cold (pci.sys/acpi.sys need _PR3 for D3cold). D3hot (PMCSR) keeps the link in
 *     L1; L2/L23 need PME_Turn_Off, which only the Qualcomm PARF/ELBI path sends (Windows does not know it).
 *   - RP1 _S0W 0 (kept) and NEW EP0 (_ADR 0 under RP1) _S0W 0, no _PRW: neither can wake from D1..D3 in S0,
 *     so no wake can be armed in D3 (DeviceWake = D0) and a wake-armed idle device stays in D0.
 *   - _OSC: CTRL &= 0x10 (was 0x14): native PME NOT granted. The RP PME/AER interrupt of the Qualcomm
 *     controller is the "global" SPI (not in _PRT) or an RP MSI through the SMMU (unvalidated): an armed but
 *     undeliverable PME would leave Wi-Fi asleep forever. PCIe Capability control (0x10) stays granted.
 *   - The RP has SltCap HotPlug+ and native hotplug is NOT granted ("BIOS controlled"): no _DSD
 *     HotPlugSupportInD3 (absent = 0), so a hotplug port is never put into D3 for hotplug signalling.
 *   - No PCI firmware _DSM (func 5 "ignore boot config" not needed: the DXE assigns no BARs; bus numbers
 *     0/1 are fixed by _CRS and match the RP programming).
 * Everything else is v29 (see v29/pipa-pci0-ssdt-v29.asl): _STA gate GCC -> PARF, _CRS bus 0-1 + MEM
 * 0x60300000..0x63FFFFFF, _PRT 0xB5..0xB8, _CCA 0.
 */
DefinitionBlock ("", "SSDT", 2, "PIPA  ", "PIPAPCI0", 0x0000030B)
{
    Scope (\_SB)
    {
        Device (PCI0)
        {
            Name (_HID, EisaId ("PNP0A08"))                 // PCI Express host bridge
            Name (_CID, EisaId ("PNP0A03"))
            Name (_UID, Zero)
            Name (_SEG, Zero)                               // MCFG segment 0: ECAM 0x60000000, buses 0-1 (D1/D2 MCFG)
            Name (_BBN, Zero)
            Name (_CCA, Zero)                               // first boot non-coherent (checklist 5.6); v29b = One later

            // INTx: GIC SPI 149..152 -> GSIV 0xB5..0xB8, level-high (sm8250.dtsi interrupt-map; A.asl)
            Name (_PRT, Package (0x04)
            {
                Package (0x04) { 0xFFFF, Zero, Zero, 0xB5 },
                Package (0x04) { 0xFFFF, One,  Zero, 0xB6 },
                Package (0x04) { 0xFFFF, 0x02, Zero, 0xB7 },
                Package (0x04) { 0xFFFF, 0x03, Zero, 0xB8 }
            })

            /*
             * Safety gate (defence in depth; the primary gate is the DXE installing this table only on S9 OK).
             * Order matters: GCC is always clocked (safe to read); PARF is read ONLY when GDSC is on and the
             * cfg_ahb branch is running (rule: PARF/PHY are never read without clocks).
             *   0x0016B004 GCC_PCIE_0_GDSCR      bit31 PWR_ON           (PipaPcieRegs.h, gcc-sm8250.c:3225)
             *   0x0016B024 GCC_PCIE0_CFG_AHB_CBCR bit31 CLK_OFF (0 = on) (PipaPcieRegs.h, clk-branch.c:63)
             *   0x01C001B0 PARF_LTSSM            bit8 LTSSM_EN, 5:0 state, 0x111 = enabled + L0 (D3c photo)
             * Any other value -> Zero (no bus, pci.sys never touches ECAM). False negative = no Wi-Fi, not a crash.
             */
            OperationRegion (GDSR, SystemMemory, 0x0016B004, 0x04)
            Field (GDSR, DWordAcc, NoLock, Preserve)
            {
                GDSC,   32
            }
            OperationRegion (GAHB, SystemMemory, 0x0016B024, 0x04)
            Field (GAHB, DWordAcc, NoLock, Preserve)
            {
                CAHB,   32
            }
            OperationRegion (PRFL, SystemMemory, 0x01C001B0, 0x04)
            Field (PRFL, DWordAcc, NoLock, Preserve)
            {
                LTSM,   32
            }
            Method (_STA, 0, Serialized)
            {
                If ((GDSC & 0x80000000) == Zero)
                {
                    Return (Zero)                           // GDSC collapsed -> PARF must not be read
                }
                If ((CAHB & 0x80000000) != Zero)
                {
                    Return (Zero)                           // cfg_ahb clock off -> PARF must not be read
                }
                If ((LTSM & 0x013F) != 0x0111)
                {
                    Return (Zero)                           // LTSSM not enabled or not in L0
                }
                Return (0x0F)
            }

            // Bus 0 = DWC root port (DBI), bus 1 = QCA6390 (iATU0 CFG shift at 0x60100000).
            // One MEM window = D3 iATU region 1 (0x60300000..0x63FFFFFF, 1:1). 0x60000000..0x602FFFFF
            // (DBI/ATU/ECAM/IO) is NOT a window. No IO window (QCA6390 has no IO BAR).
            Name (_CRS, ResourceTemplate ()
            {
                WordBusNumber (ResourceProducer, MinFixed, MaxFixed, PosDecode,
                    0x0000,             // Granularity
                    0x0000,             // Range Minimum
                    0x0001,             // Range Maximum
                    0x0000,             // Translation Offset
                    0x0002,             // Length
                    ,, )
                DWordMemory (ResourceProducer, PosDecode, MinFixed, MaxFixed, NonCacheable, ReadWrite,
                    0x00000000,         // Granularity
                    0x60300000,         // Range Minimum
                    0x63FFFFFF,         // Range Maximum
                    0x00000000,         // Translation Offset
                    0x03D00000,         // Length
                    ,, , AddressRangeMemory, TypeStatic)
            })

            // PCI Host Bridge _OSC. Native hotplug is NOT granted: RP has SltCap HotPlug+ but SltSta PresDet-
            // (lspci), pci.sys could treat the slot as empty. v30: CTRL &= 0x10 (PCIe Capability only; native
            // PME not granted: no validated RP PME interrupt -> nothing may be armed for PME wake).
            // v30b (fallback if U2 gives bugcheck 0x124 once PCI0 exists): CTRL &= 0 - not even the PCIe Capability
            // structure: the OS must leave LNKCTL (ASPM, CLKREQ, L1ss) as the DXE left it.
            Name (SUPP, Zero)
            Name (CTRL, Zero)
            Method (_OSC, 4, Serialized)
            {
                CreateDWordField (Arg3, Zero, CDW1)
                If ((Arg0 == ToUUID ("33db4d5b-1ff7-401c-9657-7441c03dd766")))
                {
                    CreateDWordField (Arg3, 0x04, CDW2)
                    CreateDWordField (Arg3, 0x08, CDW3)
                    SUPP = CDW2
                    CTRL = CDW3
                    If (((SUPP & 0x16) != 0x16))
                    {
                        CTRL &= 0x1E
                    }
                    CTRL &= Zero                            // v30b: no native control at all (no ASPM/LTR by the OS)
                    If ((Arg1 != One))
                    {
                        CDW1 |= 0x08                        // unrecognized revision
                    }
                    If ((CDW3 != CTRL))
                    {
                        CDW1 |= 0x10                        // capabilities masked
                    }
                    CDW3 = CTRL
                    Return (Arg3)
                }
                CDW1 |= 0x04                                // unrecognized UUID
                Return (Arg3)
            }

            Device (RP1)
            {
                Name (_ADR, Zero)                           // bus 0, dev 0, fn 0 = DWC root port 17cb:010b
                Name (_S0W, Zero)                           // cannot wake from D1..D3 in S0 -> stays D0 when a
                                                            // child is armed; no _PR0/_PR3 -> never D3cold
                Device (EP0)
                {
                    Name (_ADR, Zero)                       // bus 1, dev 0, fn 0 = QCA6390 17cb:1101
                    Name (_S0W, Zero)                       // no D3 wake (no _PRW, no native PME): DeviceWake D0
                }
            }
        }
    }
}

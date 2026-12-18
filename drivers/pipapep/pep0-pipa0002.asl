// SPDX-License-Identifier: MIT
/*
 * pep0-pipa0002.asl -- \_SB.PEP0 stub for pipapep v2 (minimal PEP driver, HWID ACPI\PIPA0002).
 *
 * Same shape as pep0-stub.asl / pep0-stub-pnp.asl (graft with graft_asl.py), only the _HID differs:
 *   - "PIPA0002" is a 4+4 ACPI ID, so it must be a plain String (EisaId() only takes 3 letters + 4 hex).
 *   - NOT "QCOM2519" and no _CID "PNP0D80": qcpep.wd8250 from the DriverStore must never bind here.
 *   - No _CRS (no resources), no _SUB (the real PEP0._SUB calls \_SB.PPID(), absent in the minimal base),
 *     no _DEP (PEP0 must start in the first enumeration pass, before everything that depends on it).
 *   - Keep Device(PEP0) ABOVE Device(UCP0)/Device(PTCC) in the table (namespace order = enumeration order).
 *
 * In UCP0 (ucp0-stub.asl) use ONE of:
 *     Name (_DEP, Package () { \_SB.PEP0, \_SB.PTCC })   // variant A: canonical ordering through _DEP
 *     Name (_DEP, Package () { \_SB.PTCC })              // variant B: known to enumerate tonight; PEP0 still
 *                                                        //   starts first because UCP0 waits for PTCC
 * See NOTES.md section 6 for when to pick which.
 */
DefinitionBlock ("pep0-pipa0002.aml", "DSDT", 2, "QCOMM ", "SM8250 ", 3)
{
    Scope (\_SB)
    {
        Device (PEP0)
        {
            Name (_HID, "PIPA0002")
            Name (_UID, Zero)
            Method (_STA, 0, NotSerialized)
            {
                Return (0x0F)
            }
        }
    }
}

;
; elish_smc.asm -- pipa port of elish_smc.c (v2 3890c45) for MSVC/armasm64 (MSVC has no ARM64 inline asm).
; SPDX-License-Identifier: BSD-2-Clause-Patent (same as the C original; based on lgs3137's elish_smc.asm).
;
; void elish_smc_raw(u64 regs[8]);
;   x0..x7 <- regs[0..7]; smc #0; regs[0], regs[1], regs[6], regs[7] <- x0, x1, x6, x7 (exactly as the C version).
;   SMCCC v1.0 may clobber x4..x17, so the regs pointer is kept in gElishSmcRegs (not on the stack: no frame, leaf,
;   no unwind data needed). Callers are serialized: every smc_call() runs either in the init thread or in close paths
;   that first wait for that thread (elish_sound_close).
;
        AREA    |.data|, DATA, READWRITE, ALIGN=3
gElishSmcRegs DCQ 0

        AREA    |.text|, CODE, READONLY, ALIGN=3
        EXPORT  elish_smc_raw

elish_smc_raw PROC
        ldr     x9, =gElishSmcRegs
        str     x0, [x9]
        mov     x16, x0
        ldp     x0, x1, [x16]
        ldp     x2, x3, [x16, #16]
        ldp     x4, x5, [x16, #32]
        ldp     x6, x7, [x16, #48]
        smc     #0
        ldr     x9, =gElishSmcRegs
        ldr     x9, [x9]
        stp     x0, x1, [x9]
        stp     x6, x7, [x9, #48]
        ret
        ENDP

        LTORG
        END

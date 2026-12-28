; SPDX-License-Identifier: BSD-2-Clause-Patent
; elish_smc.asm - one secure monitor call for elish_slpi.c. Our own text; it stands in for the file of the same name of elish-sensors,
; which has no licence header. MSVC has no ARM64 inline assembler, hence a separate file.
;
; void elish_smc_raw(u64 regs[8]);
;   x0..x7 are loaded from regs, smc #0 is issued, and x0, x1, x6, x7 are stored back. SMCCC lets the callee change x4..x17, so the
;   pointer waits on the stack.
        AREA    |.text|, CODE, READONLY
        EXPORT  elish_smc_raw

elish_smc_raw PROC
        sub     sp, sp, #16
        str     x0, [sp]
        mov     x9, x0
        ldp     x6, x7, [x9, #48]
        ldp     x4, x5, [x9, #32]
        ldp     x2, x3, [x9, #16]
        ldp     x0, x1, [x9]
        smc     #0
        ldr     x9, [sp]
        stp     x6, x7, [x9, #48]
        stp     x0, x1, [x9]
        add     sp, sp, #16
        ret
        ENDP

        END

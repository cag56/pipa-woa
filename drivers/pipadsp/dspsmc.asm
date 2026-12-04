;
; dspsmc.asm -- pipadsp 0.1.0.2: the ONLY smc instruction in pipadsp.sys (DSP_SMC_PROBE 1, DspMode 2 = SCM probe).
; Section DSPSMC holds this one function and its literal pool; CI: tools/no_smc.py --expect 1 --section DSPSMC.
;
; int DspSmcRaw(const DSP_SMC_IN *in, DSP_SMC_OUT *out);      in = x0, out = x1
;   in:  u64 X[8] -> x0..x7 at offsets 0..56; out: x0 @0, x1 @8, x2 @16, x3 @24, x6 @32 (dspcore.h DSP_SMC_IN/OUT).
;   Second barrier (the first is DspScmProbeOk in dspcore.h): in.x0 must be 0x42000601 (INFO_IS_CALL_AVAIL),
;   0x42000207 (PIL_PAS_IS_SUPPORTED) or 1 (resume of an INTERRUPTED call); in.x1 (arginfo) must be 1 (QCOM_SCM_ARGS(1)).
;   Anything else: returns -1 and no smc is executed. After the smc: returns 0.
;   SMCCC may clobber x4..x17 (Linux __arm_smccc_smc reloads its result pointer after smc), so the out pointer is kept in
;   gDspSmcOut (callers are serialized by DspHalScmLock); no stack frame, so this is a leaf without unwind data.
;   Host twin: test/dspmut.py translates this file to GNU as and runs it on aarch64 with a SIGILL model of the smc.
;
        AREA    |.data|, DATA, READWRITE, ALIGN=3
gDspSmcOut DCQ 0

        AREA    |DSPSMC|, CODE, READONLY, ALIGN=3
        EXPORT  DspSmcRaw

DspSmcRaw PROC
        ldr     x9, =gDspSmcOut
        str     x1, [x9]
        mov     x16, x0
        ldr     x0, [x16]
        movz    x9, #0x0601
        movk    x9, #0x4200, lsl #16
        cmp     x0, x9
        beq     DspSmcFn
        movz    x9, #0x0207
        movk    x9, #0x4200, lsl #16
        cmp     x0, x9
        beq     DspSmcFn
        cmp     x0, #1
        bne     DspSmcNo
DspSmcFn
        ldr     x1, [x16, #8]
        cmp     x1, #1
        bne     DspSmcNo
        ldp     x2, x3, [x16, #16]
        ldp     x4, x5, [x16, #32]
        ldp     x6, x7, [x16, #48]
        smc     #0
        ldr     x9, =gDspSmcOut
        ldr     x9, [x9]
        stp     x0, x1, [x9]
        stp     x2, x3, [x9, #16]
        str     x6, [x9, #32]
        mov     w0, #0
        ret
DspSmcNo
        movn    w0, #0
        ret
        ENDP

        LTORG
        END

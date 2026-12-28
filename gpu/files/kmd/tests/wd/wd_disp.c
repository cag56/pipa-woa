/* wd_disp.c - disp.c of the driver, and a way to see its two numbers of the refresh rate */
#include "../../src/disp.c"
VOID FkDispHz(PLONG Target, PUINT Panel);
VOID FkDispHz(PLONG Target, PUINT Panel) { *Target = g_TargetHz; *Panel = g_HwPanelHz; }
VOID FkCopyRow(PUCHAR Dst, const UCHAR *Src, SIZE_T Bytes);
VOID FkCopyRow(PUCHAR Dst, const UCHAR *Src, SIZE_T Bytes) { CopyRowBurst64(Dst, Src, Bytes); }

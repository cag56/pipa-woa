/*
 * pipabl_ioctl.h -- user <-> pipabl.sys contract (KTZ8866 backlight on pipa).
 * Shared by pipabl.c and mirrored by hand in ../../scripts/brightness.ps1 (numbers + struct layout).
 *
 * Device:  \\.\PipaBacklight   (WdfDeviceCreateSymbolicLink(\DosDevices\PipaBacklight))
 *          + device interface GUID_DEVINTERFACE_PIPABL (for tools that prefer SetupAPI).
 * All IOCTLs: METHOD_BUFFERED, FILE_ANY_ACCESS.  The device object SDDL allows Everyone RW (personal tablet),
 * admin is NOT required to change brightness.  Persisting a boot level (flag 1) writes the device's hardware key.
 */
#pragma once

#define PIPABL_DEVTYPE 0x8A11u   /* >= 0x8000 = vendor range */

/* CTL_CODE(0x8A11, 0x900.., METHOD_BUFFERED=0, FILE_ANY_ACCESS=0) */
#define IOCTL_PIPABL_GET_INFO   0x8A112400u   /* out PIPABL_INFO (60 bytes)                       */
#define IOCTL_PIPABL_SET_LEVEL  0x8A112404u   /* in  PIPABL_SET  (8 bytes), out PIPABL_INFO optional */
#define IOCTL_PIPABL_READ_REG   0x8A112408u   /* in  ULONG reg (0x00..0x15), out ULONG value          */
#define IOCTL_PIPABL_SET_POWER  0x8A11240Cu   /* in  ULONG 0 = backlight off (BL_EN bit6=0), 1 = on   */

#define PIPABL_MAX_LEVEL 2047u                /* 11-bit code: 0x05[7:0] = code>>3, 0x04[2:0] = code&7 */

/* PIPABL_INFO.State bits */
#define PIPABL_ST_MAPPED     0x0001u   /* SE11 + GCC + TLMM mapped                                   */
#define PIPABL_ST_CLOCKS     0x0002u   /* wrap1 core/core2x/s3 CBCR CLK_OFF == 0                    */
#define PIPABL_ST_SE_I2C     0x0004u   /* GENI_FW_REVISION_RO protocol == 3 (I2C), FIFO interface on */
#define PIPABL_ST_SE_READY   0x0008u   /* SE initialised (packing, SCL counters, CLK_SEL)           */
#define PIPABL_ST_CHIP_OK    0x0010u   /* reg 0x01 bits[5:3] == 100b (KTZ8866 device ID)             */
#define PIPABL_ST_WRITES     0x0020u   /* BlMode >= 2: brightness writes allowed                     */
#define PIPABL_ST_BL_EN      0x0040u   /* reg 0x08 bit6 (BL_EN) is set                               */
#define PIPABL_ST_DISPCTL    0x0080u   /* display-off follower registered (GUID_CONSOLE_DISPLAY_STATE) */
#define PIPABL_ST_BLANKED    0x0100u   /* currently blanked by display-off follower                  */
#define PIPABL_ST_SLIDER     0x0200u   /* follows the brightness slider (\Callback\PipaDisplayPower)  */

#pragma pack(push, 4)
typedef struct _PIPABL_INFO {
    unsigned long Version;     /* driver version (BL_VER)                                  */
    unsigned long State;       /* PIPABL_ST_*                                              */
    unsigned long Level;       /* current code read back from the chip (0..2047)           */
    unsigned long MaxLevel;    /* effective cap (registry MaxLevel, default 1228)          */
    unsigned long MinLevel;    /* registry MinLevel (default 200)                          */
    unsigned long LastError;   /* BL_E_* of the last failed transfer (0 = none)            */
    unsigned long Xfers;       /* I2C transfers done                                       */
    unsigned long Errors;      /* I2C transfers failed                                     */
    unsigned long SclHz;       /* configured SCL (approx.)                                  */
    unsigned char Regs[24];    /* KTZ8866 regs 0x00..0x17 at the time of this call (0x0F = FLAG, read clears latches) */
} PIPABL_INFO;                 /* 60 bytes */

typedef struct _PIPABL_SET {
    unsigned long Level;       /* 0..2047                                                  */
    unsigned long Flags;       /* PIPABL_SETF_*                                            */
} PIPABL_SET;
#pragma pack(pop)

#define PIPABL_SETF_PERSIST   0x1u     /* also store as BootLevel (applied at every driver start)  */
#define PIPABL_SETF_BELOWMIN  0x2u     /* allow Level < MinLevel (incl. 0 = LEDs + boost off)      */

/* {6A3C9B4E-2F0D-4C51-9B7E-8E1D5A0C7B21} */
#define PIPABL_IFACE_GUID_INIT { 0x6a3c9b4e, 0x2f0d, 0x4c51, { 0x9b, 0x7e, 0x8e, 0x1d, 0x5a, 0x0c, 0x7b, 0x21 } }

/* kshim/stdint.h -- the WDK kernel CRT (km/crt) has no <stdint.h>; gpuprobe_core.h and the vendored GpuPowerBoard.h
 * include it. Used only by the KMDF build (pipagpuprobe.vcxproj puts kshim first); host builds use the real one. */
#pragma once
#ifndef PIPA_KSHIM_STDINT_H
#define PIPA_KSHIM_STDINT_H
typedef signed char int8_t;
typedef short int16_t;
typedef int int32_t;
typedef long long int64_t;
typedef unsigned char uint8_t;
typedef unsigned short uint16_t;
typedef unsigned int uint32_t;
typedef unsigned long long uint64_t;
#ifdef _WIN64
typedef unsigned long long uintptr_t;
typedef long long intptr_t;
#define UINTPTR_MAX 0xffffffffffffffffULL
#else
typedef unsigned int uintptr_t;
typedef int intptr_t;
#define UINTPTR_MAX 0xffffffffU
#endif
#define UINT8_MAX 0xffU
#define UINT16_MAX 0xffffU
#define UINT32_MAX 0xffffffffU
#define UINT64_MAX 0xffffffffffffffffULL
#endif

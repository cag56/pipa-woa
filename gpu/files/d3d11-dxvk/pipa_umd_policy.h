/*
 * pipa: decisions of the D3D11 user-mode library that do not need Windows,
 * kept apart so that they can be tested on the host (tests/test_pipa_policy.c).
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 *  1. Which programs this library serves (first start: dwm.exe and our test).
 *  2. Which TiledResources / ConservativeRasterization tier is reported, from
 *     what the Vulkan driver answers. Same conditions as DXVK itself uses
 *     (src/d3d11/d3d11_features.cpp, DetermineTiledResourcesTier and
 *     DetermineConservativeRasterizationTier), so both sides agree.
 */
#ifndef PIPA_UMD_POLICY_H
#define PIPA_UMD_POLICY_H

#include <stdbool.h>
#include <stddef.h>

/* Registry, 64-bit view. A SOFTWARE key: the same path on the running system
 * and in an offline hive (no CurrentControlSet question). */
#define PIPA_UMD_REG_KEY          "SOFTWARE\\pipa\\Adreno650Umd"
#define PIPA_UMD_REG_PROCESS_LIST "ProcessList" /* REG_MULTI_SZ, names of programs; one entry "*" = every program */
#define PIPA_UMD_REG_LOG_FILE     "LogFile"     /* REG_SZ, full path; absent = no log file */

/* Used when the value is absent or unreadable: the narrow list. */
#define PIPA_UMD_DEFAULT_PROCESS_LIST "dwm.exe\0pipa_gputest.exe\0"

static inline char pipa_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

static inline bool pipa_name_equal(const char *a, const char *b) {
    while (*a && *b) {
        if (pipa_lower(*a) != pipa_lower(*b))
            return false;
        a++;
        b++;
    }
    return *a == *b;
}

/* File name of a full path ("C:\Windows\System32\dwm.exe" -> "dwm.exe"). */
static inline const char *pipa_base_name(const char *path) {
    const char *base = path;
    for (const char *p = path; *p; p++) {
        if (*p == '\\' || *p == '/')
            base = p + 1;
    }
    return base;
}

/* list: names, each ended by NUL, as REG_MULTI_SZ; list_size counts every byte
 * given. A missing final NUL does not read past list_size. An empty list
 * serves nobody. */
static inline bool pipa_process_allowed(const char *exe_path, const char *list, size_t list_size) {
    if (!exe_path || !list)
        return false;
    const char *exe = pipa_base_name(exe_path);
    if (!exe[0])
        return false;
    size_t i = 0;
    while (i < list_size && list[i]) {
        size_t n = 0;
        while (i + n < list_size && list[i + n])
            n++;
        if (i + n >= list_size)
            return false; /* entry without its NUL: not trusted */
        const char *entry = list + i;
        if ((n == 1 && entry[0] == '*') || pipa_name_equal(entry, exe))
            return true;
        i += n + 1;
    }
    return false;
}

/* What the Vulkan physical device answered. valid = false: nothing was read. */
typedef struct PipaVkCaps {
    bool valid;
    /* VkPhysicalDeviceFeatures */
    bool sparseBinding;
    bool sparseResidencyBuffer;
    bool sparseResidencyImage2D;
    bool sparseResidencyImage3D;
    bool sparseResidencyAliased;
    bool shaderResourceResidency;
    bool shaderResourceMinLod;
    /* VkPhysicalDeviceSparseProperties */
    bool residencyStandard2DBlockShape;
    bool residencyStandard3DBlockShape;
    bool residencyAlignedMipSize;
    bool residencyNonResidentStrict;
    /* Vulkan 1.2 */
    bool samplerFilterMinmax;
    bool filterMinmaxSingleComponentFormats;
    /* VK_EXT_conservative_rasterization */
    bool extConservativeRasterization;
    bool degenerateTrianglesRasterized;
    bool fullyCoveredFragmentShaderInputVariable;
} PipaVkCaps;

/* The base library was written for tier 2 of both; never report more. */
#define PIPA_UMD_MAX_TIER 2u

/* 0 = not supported, else the tier. Feature level 11.1 is what this library offers. */
static inline unsigned pipa_tiled_resources_tier(const PipaVkCaps *c) {
    if (!c || !c->valid
     || !c->sparseBinding
     || !c->sparseResidencyBuffer
     || !c->sparseResidencyImage2D
     || !c->sparseResidencyAliased
     || !c->residencyStandard2DBlockShape)
        return 0u;
    if (!c->shaderResourceResidency
     || !c->shaderResourceMinLod
     || !c->samplerFilterMinmax
     || !c->filterMinmaxSingleComponentFormats
     || !c->residencyNonResidentStrict
     || c->residencyAlignedMipSize)
        return 1u;
    return PIPA_UMD_MAX_TIER; /* DXVK: 2, or 3 with 3D residency */
}

static inline unsigned pipa_conservative_raster_tier(const PipaVkCaps *c) {
    if (!c || !c->valid || !c->extConservativeRasterization)
        return 0u;
    if (!c->degenerateTrianglesRasterized)
        return 1u;
    return PIPA_UMD_MAX_TIER; /* DXVK: 2, or 3 with inner coverage */
}

#endif /* PIPA_UMD_POLICY_H */

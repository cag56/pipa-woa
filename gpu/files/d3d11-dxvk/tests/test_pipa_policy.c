/*
 * pipa: host test of pipa_umd_policy.h (process list, reported tiers).
 * SPDX-License-Identifier: AGPL-3.0-or-later
 * Build: cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined tests/test_pipa_policy.c -o t && ./t
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../pipa_umd_policy.h"

static int g_run = 0;
#define CHECK(cond) do { g_run++; if (!(cond)) { \
    fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, #cond); exit(1); } } while (0)

#define LIST(s) (s), sizeof(s) /* sizeof counts the final NUL of the literal = the list end */

static PipaVkCaps all_true(void) {
    PipaVkCaps c;
    memset(&c, 1, sizeof(c));
    c.residencyAlignedMipSize = false; /* true here lowers the tier */
    return c;
}

static void test_process_list(void) {
    const char def[] = PIPA_UMD_DEFAULT_PROCESS_LIST;
    CHECK(pipa_process_allowed("C:\\Windows\\System32\\dwm.exe", def, sizeof(def)));
    CHECK(pipa_process_allowed("C:\\WINDOWS\\system32\\DWM.EXE", def, sizeof(def)));
    CHECK(pipa_process_allowed("dwm.exe", def, sizeof(def)));
    CHECK(pipa_process_allowed("C:/pipa/tp1/pipa_gputest.exe", def, sizeof(def)));
    CHECK(!pipa_process_allowed("C:\\Windows\\explorer.exe", def, sizeof(def)));
    CHECK(!pipa_process_allowed("C:\\Windows\\System32\\notdwm.exe", def, sizeof(def)));
    CHECK(!pipa_process_allowed("C:\\Windows\\System32\\dwm.exe.bak", def, sizeof(def)));
    CHECK(!pipa_process_allowed("C:\\Windows\\System32\\dwm", def, sizeof(def)));
    CHECK(!pipa_process_allowed("C:\\dwm.exe\\other.exe", def, sizeof(def)));   /* a folder named like it */
    CHECK(!pipa_process_allowed("C:\\Windows\\System32\\", def, sizeof(def)));
    CHECK(!pipa_process_allowed("", def, sizeof(def)));
    CHECK(!pipa_process_allowed(NULL, def, sizeof(def)));
    CHECK(!pipa_process_allowed("dwm.exe", NULL, 0));

    /* "*" serves everybody, wherever it stands; "*x" is only a name */
    CHECK(pipa_process_allowed("C:\\a\\edge.exe", LIST("*\0")));
    CHECK(pipa_process_allowed("C:\\a\\edge.exe", LIST("dwm.exe\0*\0")));
    CHECK(!pipa_process_allowed("C:\\a\\edge.exe", LIST("*x\0")));
    CHECK(!pipa_process_allowed("C:\\a\\edge.exe", LIST("**\0")));

    /* empty list serves nobody */
    CHECK(!pipa_process_allowed("dwm.exe", LIST("")));
    CHECK(!pipa_process_allowed("dwm.exe", "\0\0", 2));
    CHECK(!pipa_process_allowed("dwm.exe", "dwm.exe", 0));

    /* entries after the list end are not read */
    CHECK(!pipa_process_allowed("edge.exe", LIST("dwm.exe\0\0edge.exe\0")));

    /* an entry without its NUL (cut value) is not trusted, and nothing is read past the size */
    {
        char *cut = malloc(7);
        memcpy(cut, "dwm.exe", 7);
        CHECK(!pipa_process_allowed("dwm.exe", cut, 7));
        free(cut);
        char *two = malloc(11);
        memcpy(two, "a.exe\0dwm.e", 11);
        CHECK(pipa_process_allowed("a.exe", two, 11));
        CHECK(!pipa_process_allowed("dwm.e", two, 11));
        free(two);
    }
}

static void test_tiled(void) {
    PipaVkCaps c = all_true();
    CHECK(pipa_tiled_resources_tier(&c) == 2u);           /* never 3 */
    CHECK(pipa_tiled_resources_tier(NULL) == 0u);
    c.valid = false;
    CHECK(pipa_tiled_resources_tier(&c) == 0u);

    /* each condition of tier 1 alone takes it to 0 */
#define DROPS_TO(field, tier) do { PipaVkCaps x = all_true(); x.field = false; \
        CHECK(pipa_tiled_resources_tier(&x) == (tier)); } while (0)
    DROPS_TO(sparseBinding, 0u);
    DROPS_TO(sparseResidencyBuffer, 0u);
    DROPS_TO(sparseResidencyImage2D, 0u);
    DROPS_TO(sparseResidencyAliased, 0u);
    DROPS_TO(residencyStandard2DBlockShape, 0u);
    /* each condition of tier 2 alone takes it to 1 */
    DROPS_TO(shaderResourceResidency, 1u);
    DROPS_TO(shaderResourceMinLod, 1u);
    DROPS_TO(samplerFilterMinmax, 1u);
    DROPS_TO(filterMinmaxSingleComponentFormats, 1u);
    DROPS_TO(residencyNonResidentStrict, 1u);
    /* 3D residency is only for tier 3, which is never reported */
    DROPS_TO(sparseResidencyImage3D, 2u);
    DROPS_TO(residencyStandard3DBlockShape, 2u);
    /* conservative fields do not touch it */
    DROPS_TO(extConservativeRasterization, 2u);
#undef DROPS_TO
    c = all_true();
    c.residencyAlignedMipSize = true;
    CHECK(pipa_tiled_resources_tier(&c) == 1u);

    /* A650 with this Mesa: no sparse at all */
    PipaVkCaps a650;
    memset(&a650, 0, sizeof(a650));
    a650.valid = true;
    a650.samplerFilterMinmax = true;
    a650.filterMinmaxSingleComponentFormats = true;
    CHECK(pipa_tiled_resources_tier(&a650) == 0u);
    CHECK(pipa_conservative_raster_tier(&a650) == 0u);
}

static void test_conservative(void) {
    PipaVkCaps c = all_true();
    CHECK(pipa_conservative_raster_tier(&c) == 2u);       /* never 3 */
    c.fullyCoveredFragmentShaderInputVariable = false;
    CHECK(pipa_conservative_raster_tier(&c) == 2u);
    c.degenerateTrianglesRasterized = false;
    CHECK(pipa_conservative_raster_tier(&c) == 1u);
    c.extConservativeRasterization = false;
    CHECK(pipa_conservative_raster_tier(&c) == 0u);
    c = all_true();
    c.extConservativeRasterization = false;               /* properties without the extension mean nothing */
    CHECK(pipa_conservative_raster_tier(&c) == 0u);
    c = all_true();
    c.valid = false;
    CHECK(pipa_conservative_raster_tier(&c) == 0u);
    CHECK(pipa_conservative_raster_tier(NULL) == 0u);
    c = all_true();
    c.sparseBinding = false;                              /* sparse fields do not touch it */
    CHECK(pipa_conservative_raster_tier(&c) == 2u);
}

int main(void) {
    test_process_list();
    test_tiled();
    test_conservative();
    printf("test_pipa_policy: %d checks OK\n", g_run);
    return 0;
}

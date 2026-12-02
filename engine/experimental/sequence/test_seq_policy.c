/* test_seq_policy.c — [HOST] checks for the sequence output policy, including
 * agreement with the module limits it summarises. GPLv2. Part of Silver Lantern. */
#include <stdio.h>

#include "sl_seq_policy.h"
#include "../multiframe/sl_multiframe.h"
#include "../sln/sln_format.h"
#include "../superresolution/sr.h"
#include "../scratch/sl_scratch.h"

static int g_pass, g_fail;
#define CHECK(c, m) do { if (c) g_pass++; else { g_fail++; printf("  FAIL: %s (line %d)\n", m, __LINE__); } } while (0)

int main(void)
{
    int n;
    const unsigned CAM = SL_SEQ_OUT_CAMERA_DEVELOP, SLN = SL_SEQ_OUT_SLN_EXPORT;

    CHECK(SL_SEQ_CAMERA_MAX_EXPOSURES == SL_MF_CAMERA_MAX_FRAMES, "camera limit = multiframe camera policy");
    CHECK(SL_SEQ_SLN_MIN_EXPOSURES == SLN_MIN_EXPOSURES, "SLN minimum = container minimum");
    CHECK(SL_SEQ_SLN_MAX_EXPOSURES == SLN_MAX_EXPOSURES, "SLN maximum = container maximum");
    CHECK(SL_SEQ_SLN_MAX_EXPOSURES == SL_MF_MAX_FRAMES, "SLN maximum = multiframe desktop maximum");
    CHECK(SL_SEQ_SLN_MAX_EXPOSURES == SL_SR_MAX_FRAMES, "SLN maximum = super-resolution maximum");
    CHECK(SL_SEQ_SLN_MAX_EXPOSURES + 1 == SL_SCRATCH_MAX_LAYERS, "SLN maximum + output = scratch layers");

    for (n = -1; n <= 70; n++) {
        unsigned a = sl_seq_allowed(n);
        int cam = sl_seq_check(n, CAM), sln = sl_seq_check(n, SLN);
        if (n >= 1 && n <= 8) {
            CHECK((a & CAM) && cam == SL_SEQ_OK, "1..8: camera development allowed");
            CHECK(sl_seq_required(n) == 0, "1..8: no mandatory output");
        } else if (n > 8 && n <= 64) {
            CHECK(!(a & CAM) && cam == SL_SEQ_ERR_SLN_REQUIRED, ">8: camera development refused");
            CHECK(sl_seq_required(n) == SLN, ">8: SLN export mandatory");
        } else {
            CHECK(a == 0 && cam == SL_SEQ_ERR_COUNT && sln == SL_SEQ_ERR_COUNT,
                  "outside 1..64: nothing allowed");
            CHECK(sl_seq_required(n) == 0, "outside 1..64: nothing required");
        }
        if (n >= 2 && n <= 64) CHECK((a & SLN) && sln == SL_SEQ_OK, "2..64: SLN export allowed");
        if (n == 1) CHECK(!(a & SLN) && sln == SL_SEQ_ERR_COUNT, "1: SLN needs two exposures");
        /* Mutual exclusion: both, neither, or an unknown bit is refused for every n. */
        CHECK(sl_seq_check(n, CAM | SLN) == SL_SEQ_ERR_EXCLUSIVE, "both outputs refused");
        CHECK(sl_seq_check(n, 0) == SL_SEQ_ERR_EXCLUSIVE, "no output refused");
        CHECK(sl_seq_check(n, 4u) == SL_SEQ_ERR_EXCLUSIVE, "unknown output refused");
    }
    CHECK(sl_seq_error_text(SL_SEQ_ERR_SLN_REQUIRED)[0] != 0, "error text");
    printf("== %d passed, %d failed ==\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}

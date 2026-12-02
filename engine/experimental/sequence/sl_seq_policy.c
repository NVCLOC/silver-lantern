/* sl_seq_policy.c — see sl_seq_policy.h. GPLv2. Part of Silver Lantern. */
#include "sl_seq_policy.h"

unsigned sl_seq_allowed(int n)
{
    unsigned m = 0;
    if (n >= 1 && n <= SL_SEQ_CAMERA_MAX_EXPOSURES) m |= SL_SEQ_OUT_CAMERA_DEVELOP;
    if (n >= SL_SEQ_SLN_MIN_EXPOSURES && n <= SL_SEQ_SLN_MAX_EXPOSURES)
        m |= SL_SEQ_OUT_SLN_EXPORT;
    return m;
}

unsigned sl_seq_required(int n)
{
    return (n > SL_SEQ_CAMERA_MAX_EXPOSURES && n <= SL_SEQ_SLN_MAX_EXPOSURES)
           ? SL_SEQ_OUT_SLN_EXPORT : 0u;
}

int sl_seq_check(int n, unsigned request)
{
    if (request != SL_SEQ_OUT_CAMERA_DEVELOP && request != SL_SEQ_OUT_SLN_EXPORT)
        return SL_SEQ_ERR_EXCLUSIVE;
    if (sl_seq_allowed(n) & request) return SL_SEQ_OK;
    if (request == SL_SEQ_OUT_CAMERA_DEVELOP && sl_seq_required(n))
        return SL_SEQ_ERR_SLN_REQUIRED;
    return SL_SEQ_ERR_COUNT;
}

const char *sl_seq_error_text(int code)
{
    switch (code) {
    case SL_SEQ_OK: return "ok";
    case SL_SEQ_ERR_EXCLUSIVE:
        return "camera development and SLN export are mutually exclusive; request exactly one";
    case SL_SEQ_ERR_SLN_REQUIRED:
        return "more than 8 exposures: camera development is not permitted, export an SLN container";
    case SL_SEQ_ERR_COUNT:
        return "exposure count is outside the range of the requested output";
    default: return "unknown policy error";
    }
}

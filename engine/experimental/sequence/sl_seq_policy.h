/* sl_seq_policy.h — output policy for a camera exposure sequence.
 *
 * EXPERIMENTAL, outside the frozen photography surface and not linked into the
 * alpha. A camera sequence of n exposures leaves through exactly one output:
 *
 *   camera development  develop the sequence with the camera-policy pipeline
 *                       (registration + multi-frame merge, at most 8 exposures);
 *   SLN export          store the original CR2s losslessly in one .SLN container
 *                       for desktop processing (2..64 exposures).
 *
 * The two are mutually exclusive: a request naming both, or neither, is refused.
 * Above eight exposures SLN export is mandatory. The limits are the existing
 * module limits (SL_MF_CAMERA_MAX_FRAMES, SLN_MIN/MAX_EXPOSURES); the desktop
 * build asserts that they agree.
 *
 * Pure C99: no I/O, no allocation. GPLv2. Part of Silver Lantern.
 */
#ifndef SL_SEQ_POLICY_H
#define SL_SEQ_POLICY_H

#define SL_SEQ_CAMERA_MAX_EXPOSURES 8
#define SL_SEQ_SLN_MIN_EXPOSURES    2
#define SL_SEQ_SLN_MAX_EXPOSURES    64

/* Output bits. A request is one bit; a mask is what the policy allows. */
#define SL_SEQ_OUT_CAMERA_DEVELOP 1u
#define SL_SEQ_OUT_SLN_EXPORT     2u

enum {
    SL_SEQ_OK                = 0,
    SL_SEQ_ERR_EXCLUSIVE     = -1, /* zero or more than one output requested */
    SL_SEQ_ERR_SLN_REQUIRED  = -2, /* camera development above the camera limit */
    SL_SEQ_ERR_COUNT         = -3  /* exposure count outside the output's range */
};

/* Outputs permitted for an n-exposure sequence (0 when none is). */
unsigned sl_seq_allowed(int n);

/* The output a sequence must use when it has no choice: SLN export above the
 * camera limit (while the container can hold it), else 0. */
unsigned sl_seq_required(int n);

/* Check one request. Returns SL_SEQ_OK or a negative SL_SEQ_ERR_* code. */
int sl_seq_check(int n, unsigned request);

const char *sl_seq_error_text(int code);

#endif /* SL_SEQ_POLICY_H */

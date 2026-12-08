/* E1 Live View probe record (lvprobe.c). A:/SL/LVPRBnn.BIN holds q8_lvp_head (little-endian)
 * as written while Live View ran (`after` still zero), then `dumped` bytes of Canon's Live View
 * buffer from address `buffer`, then the final q8_lvp_head after the stop. A NOT_CLEANING file
 * holds the header twice and no dump.
 * GPLv2. Part of Silver Lantern. */
#ifndef SL_Q8_LVPROBE_H
#define SL_Q8_LVPROBE_H

#include <stdint.h>

#define Q8_LVP_MAGIC 0x31564C53u   /* "SLV1" */
#define Q8_LVP_SNAP 16u

enum {
    Q8_LVP_NOT_CLEANING = 1u,      /* GUI lock not set after 1.5 s, or Live View already busy */
    Q8_LVP_NO_START = 2u,          /* act 0x83 posted, MainCtrl state not 0x400 or 8 in 10 s */
    Q8_LVP_START_FAILED = 3u,      /* MainCtrl state 8: Canon's start refused */
    Q8_LVP_LIVE = 4u,              /* MainCtrl state 0x400: Live View running */
    Q8_LVP_STALE = 0x100u          /* flag: Live View stopped or moved during the dump */
};

/* Snapshots, in order: [0x27160] state, [0x1E90] GUI mode, [0x1CA4] GUI lock, [0x1C84] lock
 * count, [0x27720] busy, [0x8D68] LCD on, [0xFF98..0xFFA8] Live View parameters (Tv index,
 * mode, mode2, buffer, p[1]|p[3]<<16), [0xFFAC] memory-suite handle, [0x265A0..0x265AC]
 * LiveviewImage's copy. */
typedef struct {
    uint32_t magic, version, result;
    uint32_t t0, t_start, t_state, t_stop;      /* Canon ms clock */
    uint32_t buffer, dumped;
    uint32_t before[Q8_LVP_SNAP];               /* at the probe's start */
    uint32_t settled[Q8_LVP_SNAP];              /* 1.5 s later, before any message */
    uint32_t live[Q8_LVP_SNAP];                 /* after the start (and 1 s of frames) */
    uint32_t after[Q8_LVP_SNAP];                /* after the stop */
} q8_lvp_head;

struct q7_ctx;
int q8_lvp_rom_ok(void);

#endif

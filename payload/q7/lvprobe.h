/* A:/SL/LVPRBnn.BIN version 2: one final little-endian header followed by zero,
 * one or two complete 1080 x 240 byte LCD planes, in observation order.
 * buffer = address of first latched plane, live[9] = shared allocation base.
 * Version 1 (retired) had two headers around a partial allocation dump. GPLv2. */
#ifndef SL_Q8_LVPROBE_H
#define SL_Q8_LVPROBE_H

#include <stdint.h>

#define Q8_LVP_MAGIC 0x31564C53u   /* "SLV1" */
#define Q8_LVP_SNAP 16u

enum {
    Q8_LVP_NOT_CLEANING = 1u,      /* cancelled during the 1.5 s cleaning settle */
    Q8_LVP_NO_START = 2u,          /* act 0x83 posted, MainCtrl state not 0x400 or 8 in 10 s */
    Q8_LVP_START_FAILED = 3u,      /* MainCtrl state 8: Canon's start refused */
    Q8_LVP_LIVE = 4u,              /* two distinct LCD slots observed, no claim about their contents */
    Q8_LVP_NO_FRAME = 5u,          /* state 0x400 without two validated LCD planes */
    Q8_LVP_ABORTED = 6u,           /* lost cleaning lock, session, or capture idle */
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
    uint32_t live[Q8_LVP_SNAP];                 /* last sample before stop */
    uint32_t after[Q8_LVP_SNAP];                /* after the stop */
} q8_lvp_head;

struct q7_ctx;
int q8_lvp_rom_ok(void);

#endif

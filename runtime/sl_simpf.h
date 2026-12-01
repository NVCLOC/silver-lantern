/* sl_simpf.h -- SIMULATED Platform Contract v0.2 implementation for host tests and demos.
 *
 * Everything it reports is simulated and labelled so in its log. It models the EOS 30D
 * control set (Quick Control Dial, Main Dial, SET, MENU, INFO, JUMP) and maps it to logical
 * events; the mapping is a proposal (v0.2 S9.2), unverified on hardware. sl_simpf_key instead
 * feeds 30D MPU key messages through payload/text/sl_input.c, whose dial and SET decoding is
 * hardware-tested (docs/SL_INPUT.md). It enforces the
 * RAM budget across arenas, validates every display rect, confines storage to one host
 * directory of flat SL-owned names, and can inject storage faults.
 * Host-only (stdio + malloc). GPLv2. Part of Silver Lantern.
 */
#ifndef SL_SIMPF_H
#define SL_SIMPF_H

#include <stdio.h>
#include "sl_contract.h"

typedef enum {
    SIM_QCD_CW, SIM_QCD_CCW,     /* rear Quick Control Dial -> DOWN / UP */
    SIM_MAIN_CW, SIM_MAIN_CCW,   /* top Main Dial -> RIGHT / LEFT */
    SIM_SET, SIM_MENU, SIM_INFO,
    SIM_JUMP,                    /* deliberately unmapped: must yield SL_INPUT_NONE */
    SIM_SHUTTER_HALF,            /* two-stage shutter release */
    SIM_SHUTTER_FULL
} sl_sim_control_t;

#define SIM_FB_W 320
#define SIM_FB_H 240
#define SIM_MAX_FILES 4
#define SIM_KEYQ 32

typedef struct {
    /* configuration: set after sl_simpf_init, before use */
    const char *storage_dir;     /* NULL = no storage (the updater-context truth) */
    size_t ram_budget;           /* bytes granted across all live arenas */
    uint32_t drop_caps;          /* SL_CAP_* removed from the report, for tests */
    uint16_t minor;              /* reported contract minor version */
    long fail_write_after;       /* < 0 off; else writes fail once this many bytes are written */
    const sl_sim_control_t *script;
    int script_len;
    int verbose;                 /* print log lines */

    /* state and counters */
    int script_pos;
    SlInputEvent keyq[SIM_KEYQ];  /* decoded MPU key events, polled before the script */
    int keyq_len, keyq_pos;
    uint8_t fb[SIM_FB_W * SIM_FB_H * 3];
    FILE *files[SIM_MAX_FILES];
    long bytes_written;
    size_t arena_live, arena_peak;
    int arenas_live;
    unsigned long file_calls, present_calls, present_rejects, log_lines;
} sl_simpf_t;

void sl_simpf_init(sl_simpf_t *s);
sl_platform_t sl_simpf_platform(sl_simpf_t *s);
int sl_simpf_open_files(const sl_simpf_t *s);
int sl_simpf_write_ppm(const sl_simpf_t *s, const char *host_path);
/* Queue the logical events of one 30D MPU key message (code, param), e.g. 0xAA 0x01 for one
 * Quick Control Dial detent clockwise. Events beyond SIM_KEYQ are dropped. */
void sl_simpf_key(sl_simpf_t *s, int code, int param);

#endif /* SL_SIMPF_H */

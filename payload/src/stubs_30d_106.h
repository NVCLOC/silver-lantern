/* stubs_30d_106.h — EOS 30D firmware 1.0.6 constants for the diagnostic payload.
 *
 * Addresses are facts derived from the decrypted 30D 1.0.6 firmware by
 * tools/fw_analyze.py (see firmware/stubs/eos30d_106.eventprocs.txt and
 * HARDWARE_MAP.md). They are NOT verified on hardware. Anything that calls into
 * Canon code (FIO_*) stays behind SL_ENABLE_FIO_LOG until confirmed.
 *
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_STUBS_30D_106_H
#define SL_STUBS_30D_106_H

/* --- identity / safety gate ---
 * NOTE (Skeptic M0): the ModelID (0x80000234) and the "1.0.6"/"Canon EOS 30D"
 * strings are NOT in the loaded firmware — they live only in FIR metadata items
 * that are not mapped at runtime. 0x80000234 appears nowhere word-aligned in ROM,
 * and 0xFF810000 holds the reset stub (0xE3A00002), not the ModelID. So we gate on
 * a multi-point fingerprint of real, build-specific code words instead.
 * Values verified against the extracted 1.0.6 MAIN_FIRMWARE image; RE-VERIFY on a
 * full ROM dump (incl. bootloader) before any hardware run. The gate fails safe. */
#define SL_MODELID_30D        0x80000234u   /* [RE] FIR ModelID (metadata only) */
#define SL_ROM_BASE           0xFF810000u   /* [RE] firmware entry / image base */

#define SL_FP_ADDR0  0xFF810000u
#define SL_FP_WORD0  0xE3A00002u   /* reset stub: mov r0,#2            [RE] */
#define SL_FP_ADDR1  0xFF9373C8u
#define SL_FP_WORD1  0xE92D40F0u   /* EnableBootDisk prologue          [RE] */
#define SL_FP_ADDR2  0xFFA06068u
#define SL_FP_WORD2  0xE1A0C00Du   /* SetLvFrameRateTime handler entry [RE] */
#define SL_FP_ADDR3  0xFFB0C370u
#define SL_FP_WORD3  0xE92D4070u   /* SetAfeGain prologue              [RE] */

/* --- LED / GPIO (DIGIC II family; reconcile 0xC0220098 seen in LV reg) --- */
#define SL_LED_RED            0xC02200A0u   /* [RE, family] */
#define SL_LED_BLUE           0xC02200F0u   /* [RE, family] */
#define SL_LEDON              0x46u
#define SL_LEDOFF             0x44u

/* --- Canon event procedures of interest (handlers), for later phases ---
 * Do not call these from the diagnostic; listed for the runtime (Phase 2+). */
#define SL_RegisterEventProcedure   0xFFB1195Cu  /* [RE] hub */
#define SL_EnableBootDisk           0xFF9373C8u  /* [RE] DO NOT CALL in diag */
#define SL_DisableBootDisk          0xFF9374ACu  /* [RE] recovery lever */
#define SL_SetLvFrameRateTime       0xFFA06068u  /* [RE] handler (0xFFA060CC = registrar) */
#define SL_SetAfeGain               0xFFB0C370u  /* [RE] analog gain (Phase 6) */
#define SL_SelectAfeGainIso         0xFFB0C300u  /* [RE] */
#define SL_EnableDigitalGain        0xFFA0FF0Cu  /* [RE] */
#define SL_CaptureTestImage         0xFF812DA4u  /* [RE] capture (Phase 5) */
#define SL_GetCrawBuf               0xFF813E14u  /* [RE] RAW buffer (Phase 8) */

/* --- FIO_* file ops: NOT yet pinned for 30D; placeholders behind build flag. --- */
#ifdef SL_ENABLE_FIO_LOG
#  error "Pin and verify 30D FIO_* addresses before enabling SL_ENABLE_FIO_LOG"
   /* int sl_fio_create(const char*); int sl_fio_write(int,const void*,int); ... */
#endif

/* --- diagnostic return codes --- */
#define SL_DIAG_OK         0
#define SL_DIAG_WRONG_FW  (-1)

#endif /* SL_STUBS_30D_106_H */

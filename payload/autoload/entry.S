/* entry.S -- Silver Lantern autoload entry (route B: AUTOEXEC.BIN at normal power-on).
 *
 * The 30D bootloader's mode 6 loads AUTOEXEC.BIN as a raw ARM binary, writes it through the
 * uncached view 0x10800000 and enters it at 0x00800000 (file offset 0) after its jump routine
 * 0x10BBAC has cleared c1.V and invalidated both caches (BL11, LC1). This image is linked at
 * SL_RESV_BASE (0x0017E000), so it is position-independent until it has copied itself there.
 *
 * Entry points, all deliberately harmless:
 *   0x00  b sl_entry        the bootloader's AUTOEXEC entry (offset 0)
 *   0x30  b sl_entry        the FIR header convention, if a loader jumps past a 0x30 header
 *   0x40  sl_entry          direct entry
 * Executing any address in 0x04..0x3F simply falls through the zero words to one of those.
 *
 * The entry keeps the state the loader hands over, which is the state Canon's own cold path
 * 0xFF810000 -> usrInit runs in (LC2, R-63): c1 = 0xC005107D (protection unit, write-back I/D
 * caches, DTCM, ITCM), the stage-1 TCM regions, SVC with IRQ/FIQ off. It writes no c1, c9 or
 * interrupt-controller register. Steps:
 *   1. SVC, IRQ/FIQ off (the contract's mode; no state change on the 30D loader).
 *   2. The flag-set fallback's handoff (LC4, LC7): Canon's stage 2 ends mode 1 at 0x101CA8,
 *      [0xC0220084] = 0 and [0xC0220088] = 0x40, which powers the CF interface down before
 *      stage 1 jumps to 0xFF810000. Mode 6 enters this image with the card still powered by
 *      CF_POWER 0x101BE0 (0x46 / 0x48), a state no stock boot hands the main firmware. Then
 *      Canon's cold path 0xFF810054..0xFF810068: exactly its two MMIO writes.
 *   3. Copy this image to its link address with memmove semantics (the load base is not
 *      assumed), then clean the copy out of the write-back D-cache, drain the write buffer and
 *      invalidate the I-cache before running it (ARM946E-S c7; the 30D bootloader's own
 *      routines 0x10BA8C clean-line and 0x10BA4C invalidate-I use the same operations).
 *   4. sp = 0x1900, fp = 0 like the ROM, jump to sl_boot_c (boot.c).
 *
 * No store targets flash, NVRAM or the bootflag. GPLv2. Part of Silver Lantern. */
    .section .entry,"ax"
    .arm
    .globl _start
_start:
    b       sl_entry                /* 0x00: AUTOEXEC entry */
    .space  0x2C                    /* 0x04..0x2F */
    b       sl_entry                /* 0x30: FIR-style code offset */
    .space  0x0C                    /* 0x34..0x3F */

sl_entry:                           /* 0x40 */
    /* 1. SVC, IRQ/FIQ masked; CP15 is left exactly as the loader set it. */
    msr     cpsr_c, #0xd3

    /* 2. Mode 1's exit 0x101CA8 (CF interface off, as on Canon's flag-set fallback), then
     *    Canon's cold path (0xFF810054..0xFF810068): its only two MMIO writes. */
    ldr     r1, =0xC0220000
    mov     r2, #0
    str     r2, [r1, #0x84]
    mov     r2, #0x40
    str     r2, [r1, #0x88]
    ldr     r1, =0xC0400000
    ldr     r2, =0x00430005
    str     r2, [r1, #8]
    mov     r0, #0xC0000000
    ldr     r1, =0xD9C50000
    str     r1, [r0, #0x10]

    /* 3. Relocate this image to its link address.  r0 = load base, r1 = link base,
     *    r2 = image end.  Forward copy when link <= load; backward copy otherwise, so a
     *    load base that overlaps the destination cannot corrupt unread source words. */
    adr     r0, _start
    ldr     r1, =_start
    ldr     r2, =_image_end
    cmp     r1, r0
    beq     5f                      /* already at the link address */
    bhi     2f                      /* link > load: copy downward */
    /* forward copy: [r0,r2) -> [r1,...) */
1:  ldr     r3, [r0], #4
    str     r3, [r1], #4
    cmp     r1, r2
    blo     1b
    b       5f
    /* backward copy: last word first */
2:  sub     r3, r2, r1              /* size in bytes */
    add     r0, r0, r3              /* src end */
    mov     r1, r2                  /* dst end */
    ldr     r12, =_start            /* dst start */
4:  ldr     r3, [r0, #-4]!
    str     r3, [r1, #-4]!
    cmp     r1, r12
    bhi     4b

    /* The copy went through the write-back D-cache (RAM is region 5, C = B = 1): clean every
     * 32-byte line of [_start, _image_end) to memory, drain the write buffer, then drop any
     * stale instruction lines before executing at the link address. */
5:  ldr     r0, =_start
    bic     r0, r0, #31
6:  mcr     p15, 0, r0, c7, c10, 1  /* clean D line by address */
    add     r0, r0, #32
    cmp     r0, r2
    blo     6b
    mov     r0, #0
    mcr     p15, 0, r0, c7, c10, 4  /* drain write buffer */
    mcr     p15, 0, r0, c7, c5, 0   /* invalidate I-cache */

    /* 4. ROM-identical stack, then C at its link address */
    ldr     sp, =0x00001900
    mov     fp, #0
    ldr     pc, =sl_boot_c
    .ltorg

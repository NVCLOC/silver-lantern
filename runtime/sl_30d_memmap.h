/* sl_30d_memmap.h -- EOS 30D 1.0.6 normal-operation memory ownership boundaries.
 *
 * These are absolute RAM addresses as the main CPU sees them while Canon's shooting
 * application runs. See the runtime boot section in HARDWARE_MAP.md for the
 * pool and heap derivation from the 1.0.6 MAIN_FIRMWARE.
 *
 * The rule this header encodes is a negative one: **no region here is spare.** Each one
 * belongs to Canon and is in use at some point between usrInit and the shooting screen.
 * A resident application may use memory only after a loader or service has granted it a
 * range; nothing may be taken because it "looks free".
 *
 * What is deliberately absent: any address above 0x00800000. The FIR load address
 * 0x00800000 belongs to the bootloader/flasher path, and this investigation attributes
 * nothing above it for normal operation.
 *
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SL_30D_MEMMAP_H
#define SL_30D_MEMMAP_H

/* VxWorks system partition: kernelInit(pool start 0x2CE70, pool end sysMemTop()).
 * Canon's task stacks, TCBs and message queues come from here. */
#define SL_MM_SYS_POOL_START     0x0002CE70u
#define SL_MM_SYS_POOL_END       0x00180000u

/* Canon application heap, created by 0xFF8112E4 (which calls 0xFFB17E84 with these
 * bounds). Modules carve sub-heaps out of it (PackHeap, FileCache, SharedBuffer). */
#define SL_MM_APP_HEAP_START     0x00200000u
#define SL_MM_APP_HEAP_END       0x00800000u

#endif /* SL_30D_MEMMAP_H */

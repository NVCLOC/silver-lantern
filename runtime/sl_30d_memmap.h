/* sl_30d_memmap.h -- EOS 30D 1.0.6 normal-operation memory ownership boundaries.
 *
 * These are absolute RAM addresses as the main CPU sees them while Canon's shooting
 * application runs. Every value is re-derived from Canon's 1.0.6 MAIN_FIRMWARE by
 * tools/memory_map_check.py, which fails when a constant here stops matching the image
 * (docs/MEMORY_ARCHITECTURE.md has the derivation and the evidence for each row).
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

/* RAM image: the cold-boot .data copy destination is 0x1900 (len 0xD5F0), and usrInit
 * zeroes .bss from 0xEEF0 up to the VxWorks pool start. */
#define SL_MM_IMAGE_DATA_START   0x00001900u
#define SL_MM_IMAGE_DATA_END     0x0000EEF0u
#define SL_MM_IMAGE_BSS_START    0x0000EEF0u
#define SL_MM_IMAGE_BSS_END      0x0002CE70u

/* VxWorks system partition: kernelInit(pool start 0x2CE70, pool end sysMemTop()).
 * Canon's task stacks, TCBs and message queues come from here. */
#define SL_MM_SYS_POOL_START     0x0002CE70u
#define SL_MM_SYS_POOL_END       0x00180000u

/* The app-init service at 0xFFB1F238 is given these two 256 KiB buffers; it also allocates
 * its control block from the application heap. */
#define SL_MM_APP_BUF0_START     0x00180000u
#define SL_MM_APP_BUF0_END       0x001C0000u
#define SL_MM_APP_BUF1_START     0x001C0000u
#define SL_MM_APP_BUF1_END       0x00200000u

/* Canon application heap, created by 0xFF8112E4 (which calls 0xFFB17E84 with these
 * bounds). Modules carve sub-heaps out of it (PackHeap, FileCache, SharedBuffer). */
#define SL_MM_APP_HEAP_START     0x00200000u
#define SL_MM_APP_HEAP_END       0x00800000u

/* The application heap's partition id is stored here once 0xFF8112E4 has run. */
#define SL_MM_APP_HEAP_ID_ADDR   0x0000DFA8u

/* Allocator entry points over the application heap (ARM). None is called by Silver
 * Lantern today: they are recorded so a loader knows what a grant would look like and
 * what must never be handed a foreign pointer. */
#define SL_MM_FN_HEAP_CREATE     0xFFB17E84u   /* (start, end) -> heap id; 5 = failure  */
#define SL_MM_FN_HEAP_INIT       0xFFB18174u   /* (base, size) core initialiser         */
#define SL_MM_FN_ALLOC           0xFFB17F1Cu   /* (bytes) -> block, main heap           */
#define SL_MM_FN_FREE            0xFFB17F38u   /* (block); asserts on a foreign block   */
#define SL_MM_FN_REALLOC         0xFFB17EF8u   /* (block, bytes) -> block               */
#define SL_MM_FN_ALLOC_MEMORY    0xFFB1E6B0u   /* AllocateMemory(bytes), logged         */
#define SL_MM_FN_CORE_ALLOC      0xFFB18524u   /* (heap id, bytes) -> block             */
#define SL_MM_FN_CORE_FREE       0xFFB186ACu   /* (heap id, block)                      */

#endif /* SL_30D_MEMMAP_H */

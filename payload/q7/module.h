/* Pair one trusted boot build with one exact staged image. GPLv2. */
#ifndef SL_Q7_MODULE_H
#define SL_Q7_MODULE_H
#include <stddef.h>
#include <stdint.h>
#include "pair.inc"
/* Storage holds Q7_STORAGE bytes aligned to 8. The caller reads exactly
 * Q7_FILE bytes there. Returns the entry point or NULL on rejection.
 * Caller provides instruction cache coherence before execution. */
void *q7_relocate(void *storage);
#endif

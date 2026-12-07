/* sl_store_file.h — host-directory implementation of sl_store (POSIX or the Windows CRT).
 * EXPERIMENTAL, host-only. GPLv2. Part of Silver Lantern. */
#ifndef SL_STORE_FILE_H
#define SL_STORE_FILE_H

#include "sl_scratch.h"

typedef struct {
    char root[1024];
} sl_file_store;

/* Create `root` if needed and bind a store to it. Names are flat; separators
 * and ".." are rejected. */
int     sl_file_store_init(sl_file_store *fs, const char *root);
sl_store sl_file_store_ops(sl_file_store *fs);

#endif /* SL_STORE_FILE_H */

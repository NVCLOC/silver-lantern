#ifndef SL_SEQ_COMMON_H
#define SL_SEQ_COMMON_H

#include <stddef.h>
#include <stdint.h>
#include "sl_scratch.h"
#include "sl_store_file.h"

typedef struct {
    sl_file_store fs;
    sl_store st;
    sl_scratch *c;
    int w, h, n, rows, px_bytes;
    size_t row_bytes;
    int io_error;
} sl_seq_store_t;

int sl_seq_store_open(sl_seq_store_t *s, const char *dir, int w, int h, int n,
                      int rows, int px_bytes, int instance_id, size_t window);
void sl_seq_store_close(sl_seq_store_t *s);
int sl_seq_store_put_row(sl_seq_store_t *s, int frame, int y, const void *row);
int sl_seq_store_get(sl_seq_store_t *s, int frame, int y, int x0, int count, void *dst);

uint64_t sl_seq_fnv1a(uint64_t h, const void *data, size_t n);
uint64_t sl_seq_fnv_int(uint64_t h, long long v);

#endif

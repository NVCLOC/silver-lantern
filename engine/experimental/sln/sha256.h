/* sha256.h — self-contained SHA-256 for the .SLN container checksums.
 * GPLv2. Part of Silver Lantern.
 */
#ifndef SLN_SHA256_H
#define SLN_SHA256_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t state[8];
    uint64_t bits;
    uint8_t  block[64];
    size_t   used;
} sln_sha256_t;

void sln_sha256_init(sln_sha256_t *c);
void sln_sha256_update(sln_sha256_t *c, const void *data, size_t len);
void sln_sha256_final(sln_sha256_t *c, uint8_t out[32]);

/* Hash a file in bounded chunks (SLN_IO_BUFFER from sln_format.h is not a
 * dependency here; this uses its own 64 KiB buffer). Returns 0 on success. */
int sln_sha256_file(const char *path, uint8_t out[32], uint64_t *size_out);

#endif /* SLN_SHA256_H */

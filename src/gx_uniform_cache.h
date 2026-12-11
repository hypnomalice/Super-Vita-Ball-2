#ifndef SMBITA_GX_UNIFORM_CACHE_H
#define SMBITA_GX_UNIFORM_CACHE_H

#include <stddef.h>
#include <stdint.h>

#define SMBITA_UNIFORM_CACHE_ENTRIES 1024u

typedef struct {
    const void *program;
    uint32_t hash, key_offset, key_bytes, data_offset;
} SmbitaUniformEntry;

typedef struct {
    unsigned char *data, *keys;
    size_t data_capacity, key_capacity, data_used, key_used;
    unsigned hits, misses, fallbacks;
    SmbitaUniformEntry entries[SMBITA_UNIFORM_CACHE_ENTRIES];
} SmbitaUniformCache;

/* One scene only. The owner must finish the previous GPU user of data before
 * resetting this arena. Keys are CPU-only and can be recycled immediately. */
void smbita_uniform_cache_reset(SmbitaUniformCache *cache, void *data, size_t bytes,
                               void *keys, size_t key_bytes);
void *smbita_uniform_cache_get(SmbitaUniformCache *cache, const void *program,
                              const void *key, size_t key_bytes, size_t data_bytes,
                              int *hit);

#endif

#include "gx_uniform_cache.h"

#include <string.h>

void smbita_uniform_cache_reset(SmbitaUniformCache *c, void *data, size_t bytes,
                               void *keys, size_t key_bytes) {
    memset(c, 0, sizeof *c);
    c->data = data;
    c->data_capacity = bytes;
    c->keys = keys;
    c->key_capacity = key_bytes;
}

void *smbita_uniform_cache_get(SmbitaUniformCache *c, const void *program,
                              const void *key, size_t key_bytes, size_t data_bytes,
                              int *hit) {
    const unsigned char *p = key;
    uint32_t hash = 2166136261u;
    *hit = 0;
    size_t i = 0;
    for (; i + 4u <= key_bytes; i += 4u) {
        uint32_t word;
        memcpy(&word, p + i, 4u);
        hash = (hash ^ word) * 16777619u;
    }
    for (; i < key_bytes; ++i) hash = (hash ^ p[i]) * 16777619u;
    unsigned base = (hash ^ (uint32_t)((uintptr_t)program >> 3)) &
                    (SMBITA_UNIFORM_CACHE_ENTRIES - 4u);
    SmbitaUniformEntry *free_entry = NULL;
    for (unsigned i = base; i < base + 4u; ++i) {
        SmbitaUniformEntry *e = &c->entries[i];
        if (!e->program) { if (!free_entry) free_entry = e; continue; }
        if (e->program == program && e->hash == hash && e->key_bytes == key_bytes &&
            !memcmp(c->keys + e->key_offset, key, key_bytes)) {
            ++c->hits;
            *hit = 1;
            return c->data + e->data_offset;
        }
    }
    ++c->misses;
    size_t offset = (c->data_used + 15u) & ~(size_t)15u;
    if (!program || !data_bytes || !c->data || !c->keys || !free_entry ||
        offset > c->data_capacity || data_bytes > c->data_capacity - offset ||
        key_bytes > c->key_capacity - c->key_used || key_bytes > UINT32_MAX) {
        ++c->fallbacks;
        return NULL;
    }
    *free_entry = (SmbitaUniformEntry){program, hash, (uint32_t)c->key_used,
                                     (uint32_t)key_bytes, (uint32_t)offset};
    memcpy(c->keys + c->key_used, key, key_bytes);
    c->key_used += key_bytes;
    c->data_used = offset + data_bytes;
    memset(c->data + offset, 0, data_bytes);
    return c->data + offset;
}

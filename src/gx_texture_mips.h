#ifndef SMBITA_GX_TEXTURE_MIPS_H
#define SMBITA_GX_TEXTURE_MIPS_H
#include <stddef.h>
#include <stdint.h>

static inline size_t smbita_rgb565_mip_prefix_bytes(unsigned width, unsigned height, unsigned levels) {
    size_t bytes = 0;
    for (unsigned i = 0; i < levels; ++i) {
        bytes += (size_t)((width + 7u) & ~7u) * height * sizeof(uint16_t);
        if (width > 1) width >>= 1;
        if (height > 1) height >>= 1;
    }
    return bytes;
}

/* GXM linear mip levels have rows rounded up to eight texels. */
size_t smbita_rgb565_mip_bytes(unsigned width, unsigned height, unsigned *levels);
void smbita_rgb565_mip_write(uint16_t *dest, const uint32_t *rgba, unsigned width, unsigned height);
#endif

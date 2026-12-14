#include "gx_texture_mips.h"
#include <string.h>

size_t smbita_rgb565_mip_bytes(unsigned width, unsigned height, unsigned *levels) {
    size_t bytes = 0;
    *levels = 0;
    if (!width || !height || width > 4096 || height > 4096 ||
        (width & (width - 1)) || (height & (height - 1))) return 0;
    for (;;) {
        bytes += (size_t)((width + 7u) & ~7u) * height * sizeof(uint16_t);
        ++*levels;
        if (width == 1 && height == 1) return bytes;
        if (width > 1) width >>= 1;
        if (height > 1) height >>= 1;
    }
}

void smbita_rgb565_mip_write(uint16_t *dest, const uint32_t *rgba, unsigned width, unsigned height) {
    unsigned stride = (width + 7u) & ~7u;
    memset(dest, 0, (size_t)stride * height * sizeof(uint16_t));
    for (unsigned y = 0; y < height; ++y) {
        for (unsigned x = 0; x < width; ++x) {
            uint32_t p = rgba[(size_t)y * width + x];
            dest[(size_t)y * stride + x] = (uint16_t)(((p & 0xf8u) << 8) |
                (((p >> 8) & 0xfcu) << 3) | (((p >> 16) & 0xf8u) >> 3));
        }
    }
    while (width > 1 || height > 1) {
        unsigned next_w = width > 1 ? width / 2 : 1;
        unsigned next_h = height > 1 ? height / 2 : 1;
        unsigned next_stride = (next_w + 7u) & ~7u;
        uint16_t *next = dest + (size_t)stride * height;
        memset(next, 0, (size_t)next_stride * next_h * sizeof(uint16_t));
        for (unsigned y = 0; y < next_h; ++y) {
            unsigned y0 = height > 1 ? y * 2 : y;
            unsigned y1 = height > 1 ? y0 + 1 : y0;
            for (unsigned x = 0; x < next_w; ++x) {
                unsigned x0 = width > 1 ? x * 2 : x;
                unsigned x1 = width > 1 ? x0 + 1 : x0;
                uint16_t a = dest[(size_t)y0 * stride + x0], b = dest[(size_t)y0 * stride + x1];
                uint16_t c = dest[(size_t)y1 * stride + x0], d = dest[(size_t)y1 * stride + x1];
                unsigned r = ((a >> 11) + (b >> 11) + (c >> 11) + (d >> 11) + 2u) / 4u;
                unsigned g = (((a >> 5) & 63u) + ((b >> 5) & 63u) + ((c >> 5) & 63u) + ((d >> 5) & 63u) + 2u) / 4u;
                unsigned blue = ((a & 31u) + (b & 31u) + (c & 31u) + (d & 31u) + 2u) / 4u;
                next[(size_t)y * next_stride + x] = (uint16_t)((r << 11) | (g << 5) | blue);
            }
        }
        dest = next;
        width = next_w;
        height = next_h;
        stride = next_stride;
    }
}

#include "bitmap.h"
#include "iso.h"
#include "vita_boot_status.h"
#include "vita_config.h"

#include <stdlib.h>

extern ISOArchive *platform_get_iso_archive(void);
extern void aram_font_to_mram_font(u8 font, int page, void *dest);
extern u16 g_parse_avtext_non_alphanumeric(u16 ch);

/* Both retail fonts use the same 8x4 IA4 tile layout. Blend their intensity
 * and alpha against the opaque black framebuffer in software. */
static unsigned ink(const uint8_t *image, unsigned width, unsigned x, unsigned y)
{
    const unsigned tile = (y / 4) * (width / 8) + x / 8;
    const uint8_t texel = image[tile * 32 + (y % 4) * 8 + x % 8];
    return ((texel & 15u) * (texel >> 4) * 255u + 112u) / 225u;
}

static void blit_font(uint32_t *dest, unsigned pitch, const uint8_t *atlas, unsigned atlas_width,
                      unsigned src_x, unsigned src_y, unsigned src_w, unsigned src_h,
                      unsigned dest_w, unsigned dest_h)
{
    for (unsigned y = 0; y < dest_h; ++y)
        for (unsigned x = 0; x < dest_w; ++x) {
            const unsigned level = ink(atlas, atlas_width, src_x + x * src_w / dest_w,
                                       src_y + y * src_h / dest_h);
            dest[y * pitch + x] = 0xff000000u | level * 0x010101u;
        }
}

enum { MenuFont = 3, GlyphEdge = 24 };
struct BootGlyph {
    uint8_t image[GlyphEdge * GlyphEdge];
    unsigned left, width;
};

static int draw_message(uint32_t *pixels, unsigned pitch)
{
    static const char text[] = SMBITA_SHADER_LOADING_MESSAGE;
    struct BootGlyph *glyphs = calloc(sizeof text - 1, sizeof *glyphs);
    if (!glyphs) return 0;
    unsigned line_width = 0;
    for (unsigned i = 0; text[i]; ++i) {
        if (text[i] == ' ') {
            line_width += 13;
            continue;
        }
        const u16 code = g_parse_avtext_non_alphanumeric((unsigned char)text[i]);
        const u16 *codes = FONT_DEFINITIONS[MenuFont].string;
        int page = 0;
        while (codes[page] && codes[page] != code) ++page;
        struct BootGlyph *glyph = &glyphs[i];
        if (codes[page]) aram_font_to_mram_font(MenuFont, page, glyph->image);
        unsigned left = GlyphEdge, right = 0;
        for (unsigned y = 0; y < GlyphEdge; ++y)
            for (unsigned x = 0; x < GlyphEdge; ++x)
                if (ink(glyph->image, GlyphEdge, x, y)) {
                    if (x < left) left = x;
                    if (x >= right) right = x + 1;
                }
        if (right <= left) {
            free(glyphs);
            return 0;
        }
        glyph->left = left;
        glyph->width = right - left;
        line_width += (glyph->width * 3 + 1) / 2 + 3;
    }
    if (line_width > SMBITA_SCREEN_WIDTH) {
        free(glyphs);
        return 0;
    }
    unsigned x = (SMBITA_SCREEN_WIDTH - line_width) / 2;
    uint32_t *row = pixels + ((SMBITA_SCREEN_HEIGHT - 36) / 2) * pitch;
    for (unsigned i = 0; text[i]; ++i) {
        const struct BootGlyph *glyph = &glyphs[i];
        if (text[i] == ' ') {
            x += 13;
            continue;
        }
        const unsigned width = (glyph->width * 3 + 1) / 2;
        blit_font(row + x, pitch, glyph->image, GlyphEdge, glyph->left, 0, glyph->width, GlyphEdge, width, 36);
        x += width + 3;
    }
    free(glyphs);
    return 1;
}

static uint32_t big_endian_word(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static int draw_loading_label(uint32_t *pixels, unsigned pitch, ISOArchive *disc)
{
    static const char text[] = SMBITA_NOW_LOADING_LABEL;
    /* Story Mode's loading sprites use font 9, bitmap 80 in the common TPL. */
    enum { AtlasW = 512, AtlasH = 448, CellW = 72, CellH = 64, Cols = 7, First = '0',
           TplRecord = 4 + 80 * 16, DrawW = CellW / 2, DrawH = CellH / 2 };
    const int file = iso_path_to_index(disc, "bmp/bmp_com.tpl");
    uint8_t record[12];
    if (file < 0 || iso_file_read_at(disc, file, TplRecord, sizeof record, record) != 0 ||
        big_endian_word(record) != 2 || big_endian_word(record + 8) != (AtlasW << 16 | AtlasH)) return 0;
    const unsigned offset = big_endian_word(record + 4);
    const unsigned size = iso_entry_size(disc, file);
    if (offset > size || AtlasW * AtlasH > size - offset) return 0;
    uint8_t *atlas = malloc(AtlasW * AtlasH);
    if (!atlas) return 0;
    const int loaded = iso_file_read_at(disc, file, offset, AtlasW * AtlasH, atlas) == 0;
    if (loaded) {
        const unsigned x = SMBITA_SCREEN_WIDTH - 24 - (sizeof text - 1) * DrawW;
        const unsigned y = SMBITA_SCREEN_HEIGHT - 20 - DrawH;
        for (unsigned i = 0; text[i]; ++i) {
            if (text[i] != ' ') {
                const unsigned glyph = text[i] - First;
                blit_font(pixels + y * pitch + x + i * DrawW, pitch, atlas, AtlasW,
                          (glyph % Cols) * CellW, (glyph / Cols) * CellH, CellW, CellH, DrawW, DrawH);
            }
        }
    }
    free(atlas);
    return loaded;
}

unsigned smbita_draw_boot_loading_text(uint32_t *pixels, unsigned pitch)
{
    ISOArchive *disc = platform_get_iso_archive();
    if (!disc) return 0;
    unsigned drawn = 0;
    if (draw_message(pixels, pitch)) drawn |= SMBITA_BOOT_LOADING_MESSAGE;
    if (draw_loading_label(pixels, pitch, disc)) drawn |= SMBITA_BOOT_LOADING_LABEL;
    return drawn;
}

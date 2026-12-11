#include "vita_config.h"
#include "iso.h"
#include "render.h"
#include "stb_image.h"
#include <malloc.h>
#include <psp2/kernel/processmgr.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { CARD_W = 640, CARD_H = 480, CMPR_BYTES = CARD_W * CARD_H / 2 };
uint32_t *smbita_decode_boot_cmpr(const void *, int, int);
int smbita_gxm_present_boot_card(const uint32_t *, unsigned, unsigned);
void g_something_with_GXSetProjectionv(const Mtx44, int);
void GXSetCurrentMtx(int);
void GXLoadTexObj(GXTexObj *, int);
void GXInitTexObjLOD(GXTexObj *, int, int, float, float, float, uint8_t, uint8_t, int);
void GXSetTevOp(int, int);
extern void (*pc_tex_mem_freed_hook)(const void *, uint32_t);

static struct BootLogo {
    GXTexObj texture;
    unsigned char *tiles;
    uint32_t bytes;
} logos[2];

static uint32_t word(const unsigned char *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static uint32_t *sega_card(ISOArchive *disc)
{
    /* GM2E8P's init_sega_splash_tex reads this small-data pointer. Convert
     * DOL addresses through its own section table and bound every read. */
    unsigned char dol_offset[4], header[216], pointer[4];
    if (!iso_read_raw(disc, 0x420, sizeof dol_offset, dol_offset)) return NULL;
    const uint32_t dol = word(dol_offset);
    if (dol > UINT32_MAX - sizeof header || !iso_read_raw(disc, dol, sizeof header, header)) return NULL;
    uint32_t address = 0x801988e0u;
    for (int pass = 0; pass < 2; ++pass) {
        unsigned size = pass ? CMPR_BYTES : sizeof pointer;
        int found = 0;
        for (unsigned i = 0; i < 18; ++i) {
            const uint32_t base = word(header + 72 + i * 4);
            const uint32_t length = word(header + 144 + i * 4);
            if (address < base || length < size || address - base > length - size) continue;
            const uint64_t offset = (uint64_t)dol + word(header + i * 4) + address - base;
            if (offset + size > UINT32_MAX) return NULL;
            found = 1;
            if (!pass) {
                if (!iso_read_raw(disc, (uint32_t)offset, size, pointer)) return NULL;
                address = word(pointer);
                break;
            }
            unsigned char *raw = malloc(size);
            if (!raw) return NULL;
            uint32_t *pixels = iso_read_raw(disc, (uint32_t)offset, size, raw)
                ? smbita_decode_boot_cmpr(raw, CARD_W, CARD_H) : NULL;
            free(raw);
            return pixels;
        }
        if (!found) return NULL;
    }
    return NULL;
}

static uint32_t *adv_texture(const unsigned char *tpl, size_t size, unsigned index, unsigned edge)
{
    if (size < 4 + 16 * (index + 1) || index >= word(tpl)) return NULL;
    const unsigned char *record = tpl + 4 + index * 16;
    const unsigned offset = word(record + 4);
    if (word(record) != 14 || word(record + 8) != ((edge << 16) | edge) ||
        offset > size || edge * edge / 2 > size - offset) return NULL;
    return smbita_decode_boot_cmpr(tpl + offset, edge, edge);
}

static void stamp(uint32_t *card, const uint32_t *source, int y, int width, int height)
{
    const int x = (CARD_W - width) / 2;
    for (int row = 0; row < height; ++row)
        for (int col = 0; col < width; ++col)
            if (source[row * width + col] >> 24)
                card[(y + row) * CARD_W + x + col] = source[row * width + col];
}

static uint32_t *av_card(ISOArchive *disc)
{
    const int index = iso_path_to_index(disc, "bmp/bmp_adv.tpl");
    void *tpl;
    size_t size;
    if (index < 0 || !iso_extract_file(disc, index, &tpl, &size)) return NULL;
    uint32_t *logo = adv_texture(tpl, size, 0, 256);
    uint32_t *label = adv_texture(tpl, size, 7, 256);
    free(tpl);
    uint32_t *card = logo && label ? malloc(CARD_W * CARD_H * sizeof *card) : NULL;
    if (card) {
        for (unsigned i = 0; i < CARD_W * CARD_H; ++i) card[i] = 0xff00c0ffu;
        stamp(card, logo, 112, 256, 256);
        stamp(card, label + 200 * 256, 54, 256, 40);
    }
    free(logo);
    free(label);
    return card;
}

static uint32_t *custom_card(const char *path, int *w, int *h)
{
    FILE *file = fopen(path, "rb");
    if (!file) return NULL;
    unsigned char *compressed = NULL;
    uint32_t *pixels = NULL;
    long size;
    if (!fseek(file, 0, SEEK_END) && (size = ftell(file)) > 0 && size <= 8 * 1024 * 1024 &&
        !fseek(file, 0, SEEK_SET) && (compressed = malloc((size_t)size)) &&
        fread(compressed, 1, (size_t)size, file) == (size_t)size &&
        stbi_info_from_memory(compressed, (int)size, w, h, NULL) &&
        *w > 0 && *h > 0 && *w <= 1024 && *h <= 1024)
        pixels = (uint32_t *)stbi_load_from_memory(compressed, (int)size, w, h, NULL, 4);
    free(compressed);
    fclose(file);
    return pixels;
}

const void *smbita_controller_icon_tiles(unsigned width, unsigned height)
{
    enum { WIDTH = 64, HEIGHT = 48 };
    static unsigned char tiles[WIDTH * HEIGHT * 4] __attribute__((aligned(32)));
    static int loaded;
    if (width != WIDTH || height != HEIGHT) return NULL;
    if (loaded) return tiles;
    int w, h;
    unsigned char *pixels = (unsigned char *)custom_card("app0:boot/character-select-vita.png", &w, &h);
    if (!pixels || w != WIDTH || h != HEIGHT) {
        stbi_image_free(pixels);
        return NULL;
    }
    /* GX_RGBA8 tiles store 16 alpha/red pairs followed by 16 green/blue pairs. */
    unsigned char *tile = tiles;
    for (unsigned y = 0; y < HEIGHT; y += 4) {
        for (unsigned x = 0; x < WIDTH; x += 4, tile += 64) {
            for (unsigned i = 0; i < 16; ++i) {
                const unsigned char *p = pixels + ((y + i / 4) * WIDTH + x + i % 4) * 4;
                tile[2 * i] = p[3];
                tile[2 * i + 1] = p[0];
                tile[32 + 2 * i] = p[1];
                tile[33 + 2 * i] = p[2];
            }
        }
    }
    stbi_image_free(pixels);
    loaded = 1;
    return tiles;
}

static unsigned char vita_option_mask_pixel(const unsigned char *png, int width, int scale, unsigned x, unsigned y)
{
    unsigned alpha = 0, luma = 0;
    for (int row = 0; row < scale; ++row)
        for (int col = 0; col < scale; ++col) {
            const unsigned char *p = png + ((y * scale + row) * width + x * scale + col) * 4;
            alpha += p[3];
            luma += p[3] * (77u * p[0] + 150u * p[1] + 29u * p[2]) / 256u;
        }
    if (!alpha) return 0;
    const unsigned samples = scale * scale;
    const unsigned a4 = (alpha * 15u + samples * 127u) / (samples * 255u);
    const unsigned i4 = (luma * 15u + alpha * 127u) / (alpha * 255u);
    return (a4 << 4) | i4;
}

const void *smbita_vita_option_tiles(const void *original, unsigned width, unsigned height, unsigned format)
{
    enum { WIDTH = 224, HEIGHT = 96, CELL_W = 56, CELL_H = 48, CELL_X = CELL_W * 2 };
    /* Native Options tiles use an IA4 mask, tinted and animated by the game.
     * The custom glyph occupies the Screen cell, index 2 in the 4x2 atlas. */
    static const char icon[][24] = {
        "....###############....",
        "..##+++++++++++++++##..",
        ".#+=================+#.",
        "#+=++-------------++=+#",
        "#+=+o-===========-o+=+#",
        "#+=+=-=---------=-=+=+#",
        "#+=+o-=---------=-o+=+#",
        "#+=++-------------++=+#",
        ".#+=================+#.",
        "..##+++++++++++++++##..",
        "....###############....",
    };
    static unsigned char tiles[WIDTH * HEIGHT] __attribute__((aligned(32)));
    static int loaded;
    if (width != WIDTH || height != HEIGHT || format != 2 || !original) return NULL;
    if (loaded) return tiles;
    memcpy(tiles, original, sizeof tiles);
    int png_w = 0, png_h = 0;
    unsigned char *png = (unsigned char *)custom_card(SMBITA_DATA_DIR "/vita-options-icon.png", &png_w, &png_h);
    if (!png)
        png = (unsigned char *)custom_card("app0:boot/vita-options-icon.png", &png_w, &png_h);
    const int scale = png_w / CELL_W;
    const int use_png = png && scale > 0 && png_w == CELL_W * scale && png_h == CELL_H * scale;
    for (unsigned y = 0; y < CELL_H; ++y) {
        for (unsigned x = 0; x < CELL_W; ++x) {
            char pixel = '.';
            if (x >= 5 && x < 51 && y >= 13 && y < 35)
                pixel = icon[(y - 13) / 2][(x - 5) / 2];
            unsigned shade = pixel == '#' ? 15 : pixel == '+' ? 12 : pixel == '=' ? 9 :
                pixel == 'o' ? 14 : pixel == '-' ? 3 : 0;
            const unsigned column = x + CELL_X;
            const unsigned offset = ((y / 4) * (WIDTH / 8) + column / 8) * 32 +
                (y % 4) * 8 + column % 8;
            tiles[offset] = use_png ? vita_option_mask_pixel(png, png_w, scale, x, y) :
                shade ? 0xF0 | shade : 0;
        }
    }
    stbi_image_free(png);
    loaded = 1;
    return tiles;
}

static int prepare_logo(struct BootLogo *logo, const uint32_t *pixels, int w, int h)
{
    const int width = (w + 3) & ~3, height = (h + 3) & ~3;
    logo->bytes = (uint32_t)width * height * 4;
    logo->tiles = memalign(32, logo->bytes);
    if (!logo->tiles) return 0;
    for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
        const uint32_t pixel = pixels[(y < h ? y : h - 1) * w + (x < w ? x : w - 1)];
        unsigned char *tile = logo->tiles + ((y / 4) * (width / 4) + x / 4) * 64;
        const unsigned at = ((y & 3) * 4 + (x & 3)) * 2;
        tile[at] = 255; /* The supplied artwork is a full-screen opaque card. */
        tile[at + 1] = pixel;
        tile[at + 32] = pixel >> 8;
        tile[at + 33] = pixel >> 16;
    }
    GXInitTexObj(&logo->texture, logo->tiles, (uint16_t)w, (uint16_t)h,
                 GX_TF_RGBA8, GX_CLAMP, GX_CLAMP, 0);
    if (!logo->texture.tex_id) {
        free(logo->tiles);
        *logo = (struct BootLogo){0};
        return 0;
    }
    GXInitTexObjLOD(&logo->texture, 1, 1, 0, 0, 0, 0, 0, 0);
    return 1;
}

void smbita_prepare_boot_art(ISOArchive *disc, FILE *log)
{
    int splash_w, splash_h;
    uint32_t *splash = custom_card("app0:/sce_sys/pic0.png", &splash_w, &splash_h);
    if (splash) {
        const int shown = smbita_gxm_present_boot_card(splash, (unsigned)splash_w, (unsigned)splash_h);
        if (log) fprintf(log, "Launch splash presented by SMBITA: %d\n", shown);
        stbi_image_free(splash);
    }
    static const char *const names[] = {"presented-by-sega.png", "created-by-av.png"};
    uint32_t *(*const defaults[])(ISOArchive *) = {sega_card, av_card};
    for (unsigned i = 0; i < 2; ++i) {
        int w, h;
        char path[128];
        snprintf(path, sizeof path, SMBITA_DATA_DIR "/%s", names[i]);
        uint32_t *custom = custom_card(path, &w, &h);
        const char *source = "local PNG";
        if (!custom) {
            snprintf(path, sizeof path, "app0:boot/%s", names[i]);
            custom = custom_card(path, &w, &h);
            source = "packaged PNG";
        }
        uint32_t *pixels = custom;
        if (!pixels) {
            w = CARD_W;
            h = CARD_H;
            pixels = defaults[i](disc);
            source = pixels ? "disc" : "unavailable";
        }
        const int ready = pixels && prepare_logo(&logos[i], pixels, w, h);
        if (log) {
            fprintf(log, "Startup card %u source=%s prepared=%d\n", i + 1, source, ready);
            fflush(log);
        }
        if (custom) stbi_image_free(custom);
        else free(pixels);
    }
}

int smbita_draw_boot_logo(unsigned card, unsigned view_width, unsigned view_height)
{
    if (card >= 2 || !logos[card].tiles || !view_width || !view_height) return 0;

    Mtx44 projection;
    Mtx model;
    C_MTXOrtho(projection, 0, 1, 0, 1, 0.1f, 10);
    MTXIdentity(model);
    GXSetViewport(0, 0, view_width, view_height, 0, 1);
    GXSetScissor(0, 0, view_width, view_height);
    g_something_with_GXSetProjectionv(projection, 1);
    GXLoadPosMtxImm(model, 0);
    GXSetCurrentMtx(0);
    GXSetCullMode(GX_CULL_NONE);
    GXSetZMode(0, GX_ALWAYS, 0);
    GXSetAlphaCompare(GX_ALWAYS, 0, 0, GX_ALWAYS, 0);
    GXSetBlendMode(GX_BM_NONE, 0, 0, 0);
    GXSetNumChans(0);
    GXSetNumIndStages(0);
    GXSetNumTexGens(1);
    GXSetTexCoordGen(0, 1, 4, 60); /* 2x4, TEX0, identity. */
    GXSetNumTevStages(1);
    GXSetTevOrder(0, 0, 0, 0xff);
    GXSetTevSwapMode(0, 0, 0);
    GXSetTevOp(0, 3); /* GX_REPLACE */
    GXLoadTexObj(&logos[card].texture, 0);
    static const float corners[4][2] = {{0,0}, {1,0}, {1,1}, {0,1}};
    GXBegin(0x80, 0, 4);
    for (unsigned vertex = 0; vertex < 4; ++vertex) {
        GXPosition3f32(corners[vertex][0], corners[vertex][1], -1);
        GXTexCoord2f32(corners[vertex][0], corners[vertex][1]);
    }
    GXEnd();
    return 1;
}

int smbita_boot_logo_ready(unsigned card)
{
    return card < 2 && logos[card].tiles != NULL;
}

void smbita_release_boot_logos(void)
{
    for (unsigned i = 0; i < 2; ++i) {
        if (logos[i].tiles && pc_tex_mem_freed_hook)
            pc_tex_mem_freed_hook(logos[i].tiles, logos[i].bytes);
        free(logos[i].tiles);
        logos[i] = (struct BootLogo){0};
    }
}

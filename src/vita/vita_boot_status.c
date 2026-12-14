#include "vita_boot_status.h"
#include "vita_config.h"

#include <psp2/ctrl.h>
#include <psp2/display.h>
#include <psp2/kernel/sysmem.h>
#include <stdint.h>
#include <string.h>

enum { Width = SMBITA_SCREEN_WIDTH, Height = SMBITA_SCREEN_HEIGHT, Pitch = 960 };
typedef struct {
    uint32_t *pixels;
    unsigned pitch;
} BootCard;

/* Five-bit rows for the boot cards, which are drawn before the game font and
 * shader compiler are available. Framebuffer colors are A8B8G8R8. */
static const char glyphs[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789:/.+-abcdefghijklmnopqrstuvwxyz,";
static const uint8_t letters[][7] = {
    {14,17,17,31,17,17,17}, {30,17,17,30,17,17,30}, {14,17,16,16,16,17,14},
    {30,17,17,17,17,17,30}, {31,16,16,30,16,16,31}, {31,16,16,30,16,16,16},
    {14,17,16,23,17,17,15}, {17,17,17,31,17,17,17}, {14,4,4,4,4,4,14},
    {7,2,2,2,2,18,12}, {17,18,20,24,20,18,17}, {16,16,16,16,16,16,31},
    {17,27,21,21,17,17,17}, {17,25,21,19,17,17,17}, {14,17,17,17,17,17,14},
    {30,17,17,30,16,16,16}, {14,17,17,17,21,18,13}, {30,17,17,30,20,18,17},
    {15,16,16,14,1,1,30}, {31,4,4,4,4,4,4}, {17,17,17,17,17,17,14},
    {17,17,17,17,17,10,4}, {17,17,17,21,21,21,10}, {17,17,10,4,10,17,17},
    {17,17,10,4,4,4,4}, {31,1,2,4,8,16,31},
    {14,17,19,21,25,17,14}, {4,12,4,4,4,4,14}, {14,17,1,2,4,8,31},
    {30,1,1,14,1,1,30}, {2,6,10,18,31,2,2}, {31,16,16,30,1,1,30},
    {14,16,16,30,17,17,14}, {31,1,2,4,8,8,8}, {14,17,17,14,17,17,14},
    {14,17,17,15,1,1,14}, {0,4,4,0,4,4,0}, {1,1,2,4,8,16,16},
    {0,0,0,0,0,4,4}, {0,4,4,31,4,4,0}, {0,0,0,31,0,0,0},
    {0,0,14,1,15,17,15}, {16,16,22,25,17,17,30}, {0,0,14,17,16,17,14},
    {1,1,13,19,17,17,15}, {0,0,14,17,31,16,14}, {6,9,8,28,8,8,8},
    {0,15,17,17,15,1,14}, {16,16,22,25,17,17,17}, {4,0,12,4,4,4,14},
    {2,0,6,2,2,18,12}, {16,16,18,20,24,20,18}, {12,4,4,4,4,4,14},
    {0,0,26,21,21,21,21}, {0,0,22,25,17,17,17}, {0,0,14,17,17,17,14},
    {0,0,30,17,30,16,16}, {0,0,15,17,15,1,1}, {0,0,22,25,16,16,16},
    {0,0,15,16,14,1,30}, {8,8,28,8,8,9,6}, {0,0,17,17,17,19,13},
    {0,0,17,17,17,10,4}, {0,0,17,17,21,21,10}, {0,0,17,10,4,10,17},
    {0,0,17,17,15,1,14}, {0,0,31,2,4,8,31}, {0,0,0,0,6,4,8},
};
_Static_assert(sizeof letters / sizeof *letters == sizeof glyphs - 1, "boot glyph table");

static void rectangle(BootCard card, int x, int y, int w, int h, uint32_t color)
{
    const int left = x < 0 ? 0 : x;
    const int top = y < 0 ? 0 : y;
    const int right = x + w > Width ? Width : x + w;
    const int bottom = y + h > Height ? Height : y + h;
    for (int row = top; row < bottom; ++row)
        for (int col = left; col < right; ++col) card.pixels[row * card.pitch + col] = color;
}

static void caption_at(BootCard card, const char *line, int x, int y, int scale, uint32_t color)
{
    for (; *line; ++line, x += 6 * scale) {
        const char *glyph = strchr(glyphs, *line);
        if (!glyph) continue;
        const uint8_t *bits = letters[glyph - glyphs];
        for (int r = 0; r < 7; ++r)
            for (int c = 0; c < 5; ++c)
                if (bits[r] & (16 >> c))
                    rectangle(card, x + c * scale, y + r * scale, scale, scale, color);
    }
}

static void caption(BootCard card, const char *line, int y, int scale, uint32_t color)
{
    const int x = (Width - ((int)strlen(line) * 6 - 1) * scale) / 2;
    caption_at(card, line, x, y, scale, color);
}

static void paint_disc_error(BootCard card)
{
    for (int y = 0; y < Height; y += 48)
        for (int x = 0; x < Width; x += 48)
            rectangle(card, x, y, 48, 48, ((x + y) / 48) & 1 ? 0xff2ebbff : 0xff1598eb);
    rectangle(card, 95, 91, 784, 376, 0xff247cb4);
    rectangle(card, 88, 83, 784, 376, 0xff0f3c59);
    rectangle(card, 94, 89, 772, 364, 0xff78dbff);
    rectangle(card, 100, 95, 760, 352, 0xff1b415f);
    caption(card, "SUPER MONKEY BALL 2", 126, 4, 0xff83dcff);
    caption(card, "COMPATIBLE GAME ISO REQUIRED", 193, 4, 0xffffffff);
    caption(card, "COPY YOUR LEGAL USA GAMECUBE DUMP TO", 252, 3, 0xffd9edff);
    caption(card, SMBITA_DATA_DIR "/game.iso", 291, 4, 0xff83dcff);
    caption(card, "GM2E8P / DISC 0 / REVISION 0", 348, 3, 0xffd9edff);
    caption(card, "PRESS CROSS TO CLOSE", 397, 3, 0xff83dcff);
}

static int present_card(BootCard card)
{
    const SceDisplayFrameBuf fb = {.size = sizeof fb, .base = card.pixels, .pitch = card.pitch,
        .pixelformat = SCE_DISPLAY_PIXELFORMAT_A8B8G8R8, .width = Width, .height = Height};
    return sceDisplaySetFrameBuf(&fb, SCE_DISPLAY_SETBUF_NEXTFRAME);
}

extern unsigned smbita_draw_boot_loading_text(uint32_t *, unsigned) __attribute__((weak));

int smbita_present_shader_loading(uint32_t *pixels, unsigned pitch)
{
    const BootCard card = {pixels, pitch};
    rectangle(card, 0, 0, Width, Height, 0xff000000);
    const unsigned native = smbita_draw_boot_loading_text ? smbita_draw_boot_loading_text(pixels, pitch) : 0;
    if (!(native & SMBITA_BOOT_LOADING_MESSAGE))
        caption(card, SMBITA_SHADER_LOADING_MESSAGE, 258, 4, 0xffffffff);
    if (!(native & SMBITA_BOOT_LOADING_LABEL))
        caption_at(card, SMBITA_NOW_LOADING_LABEL, Width - 285, Height - 47, 4, 0xffffffff);
    return present_card(card);
}

void smbita_show_disc_error(void)
{
    const unsigned size = (Pitch * Height * 4u + 0x3ffffu) & ~0x3ffffu;
    const SceUID memory = sceKernelAllocMemBlock("SMBITA disc error", SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, size, NULL);
    if (memory < 0) return;
    void *base = NULL;
    if (sceKernelGetMemBlockBase(memory, &base) < 0 || !base) {
        sceKernelFreeMemBlock(memory);
        return;
    }
    const BootCard card = {base, Pitch};
    paint_disc_error(card);
    if (present_card(card) < 0) {
        sceKernelFreeMemBlock(memory);
        return;
    }
    /* This allocation remains the display source until process exit. */
    int released = 0;
    for (;;) {
        SceCtrlData pad;
        if (sceCtrlPeekBufferPositive(0, &pad, 1) > 0) {
            if (!(pad.buttons & SCE_CTRL_CROSS)) released = 1;
            else if (released) return;
        }
        sceDisplayWaitVblankStart();
    }
}

#include "gc_memory.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __vita__
#include <psp2/kernel/sysmem.h>
#endif

enum { GC_RAM_BYTES = 0x1800000, GC_BUS_CLOCK = 162000000 };
#define GC_RAM_ADDRESS UINT32_C(0x80000000)
static uint8_t *ram;
#ifdef __vita__
static SceUID ram_block = -1;
#endif

int gc_mem_init(void)
{
    if (ram) return 0; /* Idempotent: never wipe a live game's arena. */
#ifdef __vita__
    ram_block = sceKernelAllocMemBlock("SMBITA GC RAM", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW,
        GC_RAM_BYTES, NULL);
    if (ram_block < 0 || sceKernelGetMemBlockBase(ram_block, (void **)&ram) < 0) {
        if (ram_block >= 0) sceKernelFreeMemBlock(ram_block);
        ram_block = -1;
        ram = NULL;
    }
#else
    ram = malloc(GC_RAM_BYTES);
#endif
    if (!ram) {
        fprintf(stderr, "SMBITA: cannot allocate translated GameCube RAM\n");
        abort();
    }
    memset(ram, 0, GC_RAM_BYTES);
    memcpy(ram, "GM2E8P", 6);
    const uint32_t words[][2] = {
        {0xf8, GC_BUS_CLOCK}, {0xfc, 486000000}, {0xf0, GC_RAM_BYTES}, {0x28, GC_RAM_BYTES}
    };
    for (unsigned i = 0; i < sizeof(words) / sizeof(words[0]); ++i)
        memcpy(ram + words[i][0], &words[i][1], 4);
    /* Preserve upstream's return convention: zero means relocated, not failure. */
    return 0;
}

void smbita_gc_mem_shutdown(void)
{
#ifdef __vita__
    if (ram_block >= 0) sceKernelFreeMemBlock(ram_block);
    ram_block = -1;
#else
    free(ram);
#endif
    ram = NULL;
}

uint8_t *gc_mem_ptr(uint32_t address)
{
    if (!ram || address < GC_RAM_ADDRESS || address - GC_RAM_ADDRESS >= GC_RAM_BYTES)
        return NULL;
    return ram + (address - GC_RAM_ADDRESS);
}

static uint32_t arena_address(unsigned offset)
{
    if (!ram || (uintptr_t)(ram + offset) > UINT32_MAX) {
        fprintf(stderr, "SMBITA: arena requires initialized 32-bit pointers\n");
        abort();
    }
    return (uint32_t)(uintptr_t)(ram + offset);
}

uint32_t gc_arena_lo_initial(void) { return arena_address(0x503100); }
uint32_t gc_arena_hi_initial(void) { return arena_address(GC_RAM_BYTES - 0x10000); }
uint32_t smbita_gc_bus_clock(void) { return GC_BUS_CLOCK; }

#include "gc_memory.h"
#include <assert.h>
#include <stdint.h>
#include <string.h>

int main(void)
{
    assert(gc_mem_ptr(0x80000000u) == NULL);
    assert(gc_mem_init() == 0);
    uint8_t *base = gc_mem_ptr(0x80000000u);
    assert(base && !memcmp(base, "GM2E8P", 6));
    assert(gc_mem_ptr(0x7fffffffu) == NULL);
    assert(gc_mem_ptr(0x81800000u) == NULL);
    assert(gc_mem_ptr(UINT32_MAX) == NULL);
    assert(gc_mem_ptr(0x817fffffu) == base + 0x17fffff);
    uint32_t clock;
    memcpy(&clock, gc_mem_ptr(0x800000f8u), 4);
    assert(clock == 162000000 && smbita_gc_bus_clock() == clock);
    base[0x503100] = 123;
    assert(gc_mem_init() == 0);
    assert(base == gc_mem_ptr(0x80000000u) && base[0x503100] == 123);
    smbita_gc_mem_shutdown();
    smbita_gc_mem_shutdown();
    assert(gc_mem_ptr(0x80000000u) == NULL);
    gc_mem_init();
    assert(gc_mem_ptr(0x80503100u)[0] == 0);
    smbita_gc_mem_shutdown();
}

#ifndef SMBITA_GC_MEMORY_H
#define SMBITA_GC_MEMORY_H
#include <stdint.h>

/* Same public memory-shim signatures as smb2-pc; addresses are translated,
 * never assumed to be mapped at the GameCube's fixed virtual address. */
int gc_mem_init(void);
void smbita_gc_mem_shutdown(void);
uint8_t *gc_mem_ptr(uint32_t address);
uint32_t gc_arena_lo_initial(void);
uint32_t gc_arena_hi_initial(void);
uint32_t smbita_gc_bus_clock(void);
#endif

#include "core_probe.h"
#include "pc_detmath.h"
#include "gc_stick.h"
#include "iso.h"
#include "gc_memory.h"
#include "runtime_probe.h"
#include <math.h>
#include <string.h>

int smbita_core_probe(FILE *report, const char *disc_path)
{
    int8_t x = 0, y = 0;
    GcsPadConfig pad;
    gcs_config_defaults(&pad);
    gcs_map_stick(&pad, GCS_MAIN, 0, 0, &x, &y, NULL);
    if (x || y || pc_sqrt(4) != 2 || pc_sin(0) != 0 || pc_cos(0) != 1) {
        fprintf(report, "core arithmetic/stick check FAILED\n");
        return 1;
    }
    fprintf(report, "core arithmetic/stick check passed; not gameplay validation\n");
    if(smbita_runtime_probe(report))return 6;
#ifdef SMBITA_PROBE_GAME_INPUT
    extern int smbita_game_input_probe(FILE *);
    if(smbita_game_input_probe(report))return 9;
#endif
#ifdef SMBITA_PROBE_AUDIO
    extern int smbita_audio_probe(FILE *);
    extern int smbita_audio_device_probe(FILE *);
    if(smbita_audio_probe(report) || smbita_audio_device_probe(report))return 8;
#endif
    gc_mem_init();
    uint8_t *id = gc_mem_ptr(UINT32_C(0x80000000));
    int memory_ok = id && !memcmp(id, "GM2E8P", 6) && smbita_gc_bus_clock() == 162000000;
#if UINTPTR_MAX == UINT32_MAX
    memory_ok = memory_ok && gc_arena_lo_initial() == (uintptr_t)(id + 0x503100) &&
        gc_arena_hi_initial() == (uintptr_t)(id + 0x17f0000);
#endif
    fprintf(report, "translated GameCube RAM check %s\n", memory_ok ? "passed" : "FAILED");
#ifdef SMBITA_PROBE_SDK
    extern int smbita_sdk_probe(FILE *);
    if(memory_ok && smbita_sdk_probe(report)){smbita_gc_mem_shutdown();return 7;}
#endif
    smbita_gc_mem_shutdown();
    if (!memory_ok) return 4;
    ISOArchive *disc = iso_open(disc_path);
    if (!disc) {
        fprintf(report, "Local player-supplied game.iso not opened\n");
        return 2;
    }
    const GCDiscHeader *header = iso_archive_header(disc);
    int supported = header && !memcmp(header->game_code, "GM2E", 4) &&
        !memcmp(header->maker_code, "8P", 2) && !header->disc_id && !header->version;
    fprintf(report, "disc compatibility=%s; entries=%d; Main Game is not yet linked\n",
        supported ? "GM2E8P disc0 revision0" : "unsupported", iso_entry_count(disc));
    iso_close(disc);
#ifdef SMBITA_PROBE_STAGE
    extern int smbita_stage_probe(FILE *,const char *);
    if(supported && smbita_stage_probe(report,disc_path))return 12;
#elif defined(SMBITA_PROBE_BACKEND)
    extern int smbita_backend_probe(FILE *);
    if(supported && smbita_backend_probe(report))return 11;
#elif defined(SMBITA_PROBE_GX)
    extern int smbita_gx_shader_probe(FILE *);
    if(supported && smbita_gx_shader_probe(report))return 10;
#endif
    if(supported)fprintf(report,"SMBITA diagnostic complete status=0\n");
    return supported ? 0 : 3;
}

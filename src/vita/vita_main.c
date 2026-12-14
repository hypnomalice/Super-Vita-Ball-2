#include <stdio.h>
#include <stdlib.h>

#include "vita_config.h"
extern int smbita_boot_main_game(FILE *log, const char *iso_path);
#ifdef SMBITA_LIVEAREA_REFRESH_ON_BOOT
extern void smbita_refresh_livearea(FILE *log);
#endif

#ifdef __vita__
/* Main Game needs room for the 24 MiB GC arena, 16 MiB audio queue, decoded
 * MusyX PCM sound banks, and font/texture staging alongside GXM pools. */
int _newlib_heap_size_user=128*1024*1024;
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#endif

/* PS Vita entry point: initializes data directories and launches Main Game. */
int main(void) {
#ifdef __vita__
    sceIoMkdir(SMBITA_DATA_DIR, 0777);
    sceIoMkdir(SMBITA_ASSETS_DIR, 0777);
    sceIoMkdir(SMBITA_SAVE_DIR, 0777);

    int status = 5;
    FILE *log = fopen(SMBITA_LOG_PATH, "w");
    if (log) {
        setvbuf(log,NULL,_IONBF,0);
        status = 0;
        fprintf(log, "SMBITA native bring-up (target %dx%d @ %d FPS, party=%d, extras=%d)\n",
                SMBITA_SCREEN_WIDTH, SMBITA_SCREEN_HEIGHT, SMBITA_TARGET_FPS,
                SMBITA_ENABLE_PARTY_GAMES, SMBITA_ENABLE_EXTRAS);
    }
#ifdef SMBITA_LIVEAREA_REFRESH_ON_BOOT
    if (log)
        smbita_refresh_livearea(log);
#endif
    status = smbita_boot_main_game(log, SMBITA_DATA_DIR "/game.iso");
    if (log) fclose(log);

    sceKernelExitProcess(status);
#endif
    return 0;
}

FILE *smbita_open_setting_paths(const char *override_path, const char *default_path)
{
    FILE *file = fopen(override_path, "r");
    return file ? file : fopen(default_path, "r");
}

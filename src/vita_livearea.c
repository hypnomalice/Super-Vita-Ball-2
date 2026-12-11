#include <stdio.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/sysmodule.h>

#include "vita_config.h"

/* The 3.60 import library exports these calls even in SDKs that predate
 * psp2/livearea.h. They address the calling title through SceShell. */
extern int sceLiveAreaReplaceAllAsync(const char *contents_path);
extern int sceLiveAreaGetStatus(void);

void smbita_refresh_livearea(FILE *log)
{
    static const char marker[] = SMBITA_DATA_DIR "/livearea-" SMBITA_TITLE_ID "-r" SMBITA_LIVEAREA_REVISION ".ok";
    static const char contents[] = "app0:/sce_sys/livearea/contents";
    SceIoStat stat;
    if (sceIoGetstat(marker, &stat) >= 0)
        return;

    int rc = sceSysmoduleIsLoaded(SCE_SYSMODULE_LIVEAREA);
    if (rc < 0)
        rc = sceSysmoduleLoadModule(SCE_SYSMODULE_LIVEAREA);
    if (rc < 0) {
        fprintf(log, "SMBITA LiveArea module load returned 0x%08x\n", (unsigned)rc);
        return;
    }

    rc = sceLiveAreaReplaceAllAsync(contents);
    if (rc == 0) {
        /* Give SceShell a short window to confirm the update before startup.
         * The request can still finish in SceShell after this window. */
        for (unsigned attempt = 0; attempt < 25; ++attempt) {
            rc = sceLiveAreaGetStatus();
            if (rc != 1)
                break;
            sceKernelDelayThread(10000);
        }
    }
    fprintf(log, "SMBITA LiveArea revision %s update returned 0x%08x\n",
            SMBITA_LIVEAREA_REVISION, (unsigned)rc);
    if (rc == 0) {
        FILE *receipt = fopen(marker, "w");
        if (receipt)
            fclose(receipt);
        else
            fprintf(log, "SMBITA could not save the LiveArea revision marker\n");
    }
}

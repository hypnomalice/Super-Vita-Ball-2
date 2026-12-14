#include "vita_pgo.h"
#include "vita_config.h"
#include "vita_load_prof.h"

#include <stdio.h>
#include <stdlib.h>
#include <psp2/io/stat.h>

#define SMBITA_PGO_DIR SMBITA_DATA_DIR "/pgo"

/* VitaSDK provides these GCC entry points in libgcov without gcov.h. */
struct gcov_info;
void __gcov_info_to_gcda(const struct gcov_info *, void (*)(const char *, void *),
                        void (*)(const void *, unsigned, void *),
                        void *(*)(unsigned, void *), void *);
void __gcov_filename_to_gcfn(const char *, void (*)(const void *, unsigned, void *), void *);

extern const struct gcov_info *const __gcov_info_start[];
extern const struct gcov_info *const __gcov_info_end[];
void gxm_render_thread_drain(void);

typedef struct {
    FILE *file;
    unsigned bytes;
    int failed;
} ProfileStream;

static void profile_write(const void *data, unsigned bytes, void *context)
{
    ProfileStream *stream = context;
    if (stream->failed) return;
    if (fwrite(data, 1, bytes, stream->file) != bytes) stream->failed = 1;
    else stream->bytes += bytes;
}

static void profile_filename(const char *name, void *context)
{
    __gcov_filename_to_gcfn(name, profile_write, context);
}

static void *profile_allocate(unsigned bytes, void *context)
{
    (void)context;
    return malloc(bytes);
}

void smbita_pgo_checkpoint(unsigned stage)
{
    /* Separate runs each produce a full process snapshot. Merge them on the
     * host so repeated checkpoints in one process are never double-counted. */
    static int exported;
    if (exported) return;
    gxm_render_thread_drain();
    sceIoMkdir(SMBITA_PGO_DIR, 0777);
    char path[96], partial[96];
    snprintf(path, sizeof path, SMBITA_PGO_DIR "/%03u.gcov", stage);
    snprintf(partial, sizeof partial, SMBITA_PGO_DIR "/%03u.partial", stage);
    ProfileStream stream = {.file = fopen(partial, "wb")};
    unsigned objects = 0;
    if (stream.file) {
        static char buffer[32 * 1024];
        setvbuf(stream.file, buffer, _IOFBF, sizeof buffer);
        for (const struct gcov_info *const *info = __gcov_info_start;
             info != __gcov_info_end && !stream.failed; ++info) {
            __gcov_info_to_gcda(*info, profile_filename, profile_write, profile_allocate, &stream);
            ++objects;
        }
        if (fclose(stream.file) != 0 || !stream.bytes)
            stream.failed = 1;
        if (!stream.failed && rename(partial, path) != 0)
            stream.failed = 1;
    } else stream.failed = 1;
    if (stream.failed) remove(partial);
    exported = !stream.failed;
    char line[120];
    int size = snprintf(line, sizeof line, "PGO stage=%u objects=%u bytes=%u status=%s",
                        stage, objects, stream.bytes, stream.failed ? "failed" : "ready");
    if (size > 0 && (size_t)size < sizeof line) smbita_frame_log_submit(line, (size_t)size);
}

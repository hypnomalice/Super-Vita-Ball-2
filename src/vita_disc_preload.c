#include "vita_disc_preload.h"
#include "vita_load_prof.h"
#include "iso.h"
#include "platform.h"

#include <psp2/io/fcntl.h>
#include <psp2/kernel/threadmgr.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The original disc cache issues one 60 KiB preload at a time. Keep its
 * completion callback and all writes to game memory on the game thread. */
#define PRELOAD_CHUNK_BYTES 0xF000u
#define DISC_CACHE_LIMIT (16u * 1024u * 1024u)
#define READY_MUSIC_CACHE_LIMIT (8u * 1024u * 1024u)
#define STORY_AUDIO_CACHE_LIMIT (6u * 1024u * 1024u)
#define STORY_SCENE_CACHE_LIMIT (7u * 1024u * 1024u)
#define DISC_CACHE_CHUNK (128u * 1024u)
/* Two overlapping stereo tracks during fades, still 1 MiB in total. */
#define STREAM_SLOTS 4u
#define STREAM_HALF_BYTES (128u * 1024u)
#define CACHE_STARTUP 3u

/* In load order, based on the physical Vita's menu and Beginner Stage 1 traces.
 * Paths refer to the player's validated image, with no extracted files on disk. */
static const char *const cache_paths[] = {
    "snd/stream/avlogo_L.dsp", "snd/stream/avlogo_R.dsp", "bmp/bmp_adv.lz",
    "stgname/usa.str", "init/m_main.tpl",
    "stage/st003.tpl", "stage/st003.gma", "stage/STAGE003.lz", "bmp/bmp_sel.tpl",
    "ape/aiai_sl.gma", "ape/aiai_sl.tpl", "ape/meemee_sl.gma", "ape/meemee_sl.tpl",
    "ape/baby_sl.gma", "ape/baby_sl.tpl", "ape/gongon_sl.gma", "ape/gongon_sl.tpl",
    "ape/aiai_main.mta",
    "snd/mkb/sel.samp", "snd/mkb/sel.sdir", "snd/mkb/sel.proj", "snd/mkb/sel.pool",
    "init/sel.lz", "bmp/bmp_sel2.tpl", "bg/bg_jun.tpl", "bg/bg_jun.gma",
    "snd/stream/sel_def_L.dsp", "snd/stream/sel_def_R.dsp",
    "bg/bg_jun2.tpl", "bg/bg_jun2.gma", "stage/STAGE001.lz",
    "stage/st001.tpl", "stage/st001.gma", "bmp/bmp_nml.tpl",
    "snd/stream/jungle_L.dsp", "snd/stream/jungle_R.dsp",
    "snd/stream/10min1_L.dsp", "snd/stream/10min1_R.dsp",
    "bmp/bmp_how.tpl", "ape/aiai_m.tpl", "ape/aiai_m.gma",
    /* Park and Pot can resume either track at a saved playback offset. */
    "snd/stream/yuenchi_L.dsp", "snd/stream/yuenchi_R.dsp",
    "snd/stream/nabe_L.dsp", "snd/stream/nabe_R.dsp",
    /* Time-over cue. Its header reads otherwise stall the transition. */
    "snd/stream/10min2_L.dsp", "snd/stream/10min2_R.dsp",
    /* Opening World 1 assets, prefetched while the Story save screen is up. */
    "bg/bg_tar2.tpl", "stage/st401.tpl", "stage/st401.gma", "bg/bg_tar2.gma",
    "snd/stream/s1a_sng1_L.dsp", "snd/stream/s1a_sng1_R.dsp",
    "snd/stream/sel_world_L.dsp", "snd/stream/sel_world_R.dsp",
    /* Start the measured late-opening cue first. Keep the opening cutscene's
     * immutable stereo tracks ready before AUTHOR needs synchronous reads. */
    "snd/stream_se/s01_001_l.dsp", "snd/stream_se/s01_001_r.dsp",
    "snd/stream_se/s01_000_l.dsp", "snd/stream_se/s01_000_r.dsp",
    "snd/stream_se/s01_004_l.dsp", "snd/stream_se/s01_004_r.dsp",
    "snd/stream_se/s01_007_l.dsp", "snd/stream_se/s01_007_r.dsp",
    "snd/stream_se/s01_008_l.dsp", "snd/stream_se/s01_008_r.dsp",
    "snd/stream_se/s01_009_l.dsp", "snd/stream_se/s01_009_r.dsp",
    "snd/stream_se/s01_012_l.dsp", "snd/stream_se/s01_012_r.dsp",
    "snd/stream_se/s01_013_l.dsp", "snd/stream_se/s01_013_r.dsp",
    "snd/stream_se/s01_014_l.dsp", "snd/stream_se/s01_014_r.dsp",
    "snd/stream_se/s01_015_l.dsp", "snd/stream_se/s01_015_r.dsp",
    "snd/stream_se/s01_018_l.dsp", "snd/stream_se/s01_018_r.dsp",
};

typedef struct {
    int index;
    uint32_t size;
    SceOff offset;
    unsigned char *data;
    atomic_uint published;
    unsigned phase;
    bool failed;
} CachedAsset;

static CachedAsset cache[sizeof cache_paths / sizeof cache_paths[0]];
static ISOArchive *cache_archive;
static unsigned cache_count;
static atomic_bool cache_started;
static atomic_uint cache_ready_bytes;
static atomic_uint cache_phase;
static atomic_bool story_audio_requested;

enum { PRELOAD_IDLE, PRELOAD_PENDING, PRELOAD_DONE };
enum { HALF_EMPTY = 0, HALF_FILLING = 1, HALF_READY = 2 };
typedef struct {
    atomic_int state;
    int index;
    uint32_t base;
    uint32_t valid;
    uint32_t file_size;
    SceOff image_offset;
    unsigned char *data;
} StreamHalf;
typedef struct {
    int index;
    unsigned lru;
    uint32_t loop_start, loop_end;
    bool at_wrap;
    StreamHalf half[2];
} StreamSlot;
static StreamSlot stream_slots[STREAM_SLOTS];
static unsigned stream_lru_clock;
/* A fading track or voice can evict sample data between the header and
 * first music read. Retain loop addresses independently of the two banks. */
typedef struct { int index; uint32_t start, end; } StreamLoop;
static StreamLoop stream_loops[16];
static unsigned stream_loop_next;
static SceUID preload_fd = -1, preload_wake = -1, preload_thread = -1;
static atomic_int preload_state;
static atomic_bool preload_quit;
static struct {
    ISOArchive *archive;
    int index;
    uint32_t offset, length, file_bytes;
    SceOff image_offset;
    void *dest;
    struct DiscFileInfo *file;
    SmbitaDiscCallback callback;
    uint64_t elapsed_us;
    bool succeeded;
    unsigned char data[PRELOAD_CHUNK_BYTES];
} request;

static void disc_cache_init(ISOArchive *archive) {
    cache_archive = archive;
    memset(stream_loops, 0, sizeof stream_loops);
    stream_loop_next = 0;
    cache_count = 0;
    atomic_store(&cache_started, false);
    atomic_store(&cache_ready_bytes, 0);
    atomic_store(&cache_phase,0);
    if (!archive || iso_archive_is_gamedata(archive)) return;
    atomic_store(&story_audio_requested, false);
    uint32_t reserved[4] = {0};
    for (unsigned i = 0; i < sizeof cache_paths / sizeof cache_paths[0]; ++i) {
        int index = iso_path_to_index(archive, cache_paths[i]);
        const ISOFileEntry *entry = iso_get_file(archive, index);
        if (!entry || entry->is_directory || !entry->size) continue;
        const int story_audio = !strncmp(cache_paths[i], "snd/stream_se/", sizeof("snd/stream_se/")-1) ||
            strstr(cache_paths[i], "s1a_sng1_") || strstr(cache_paths[i], "sel_world_");
        const int story_scene = strstr(cache_paths[i], "bg_tar2.") || strstr(cache_paths[i], "st401.");
        const int ready_music = strstr(cache_paths[i], "yuenchi_") ||
            strstr(cache_paths[i], "nabe_") || strstr(cache_paths[i], "10min2_");
        const unsigned budget = story_scene ? 3 : story_audio ? 2 : ready_music;
        const uint32_t limit = story_audio ? STORY_AUDIO_CACHE_LIMIT :
            story_scene ? STORY_SCENE_CACHE_LIMIT : ready_music ? READY_MUSIC_CACHE_LIMIT : DISC_CACHE_LIMIT;
        if (entry->size > limit - reserved[budget]) continue;
        unsigned char *data = story_scene ? NULL : malloc(entry->size);
        if (!story_scene && !data) continue;
        CachedAsset *asset = &cache[cache_count++];
        asset->index = index;
        asset->size = entry->size;
        asset->offset = entry->offset;
        asset->data = data;
        asset->phase = !strncmp(cache_paths[i],"stage/",6) ||
            !strncmp(cache_paths[i],"ape/",4) || strstr(cache_paths[i],"bg_jun2") ||
            strstr(cache_paths[i],"bmp_nml") || ready_music ? 1u : 0u;
        /* Mode Select assets must be ready before pressing Start. */
        if (!strcmp(cache_paths[i], "stage/st003.tpl") ||
            !strcmp(cache_paths[i], "stage/st003.gma") ||
            !strcmp(cache_paths[i], "stage/STAGE003.lz") ||
            strstr(cache_paths[i], "_sl.")) asset->phase = 0;
        if (story_audio || story_scene) asset->phase = 2;
        if (!strncmp(cache_paths[i], "snd/stream/avlogo_", sizeof("snd/stream/avlogo_") - 1) ||
            !strcmp(cache_paths[i], "bmp/bmp_adv.lz")) asset->phase = CACHE_STARTUP;
        asset->failed=false;
        atomic_store(&asset->published, 0);
        reserved[budget] += entry->size;
    }
    for (unsigned s = 0; s < STREAM_SLOTS; ++s) {
        stream_slots[s].index = -1;
        stream_slots[s].lru = 0;
        for (unsigned h = 0; h < 2u; ++h) {
            atomic_store(&stream_slots[s].half[h].state, HALF_EMPTY);
            stream_slots[s].half[h].index = -1;
            stream_slots[s].half[h].base = 0;
            stream_slots[s].half[h].valid = 0;
            stream_slots[s].half[h].data = malloc(STREAM_HALF_BYTES);
        }
    }
}

static void disc_cache_clear(void) {
    for (unsigned i = 0; i < cache_count; ++i) free(cache[i].data);
    cache_count = 0;
    for (unsigned s = 0; s < STREAM_SLOTS; ++s) {
        for (unsigned h = 0; h < 2u; ++h) {
            free(stream_slots[s].half[h].data);
            stream_slots[s].half[h].data = NULL;
            atomic_store(&stream_slots[s].half[h].state, HALF_EMPTY);
        }
        stream_slots[s].index = -1;
    }
    cache_archive = NULL;
}

void smbita_disc_cache_begin(void) {
    if (preload_thread < 0 || !cache_count ||
        atomic_load_explicit(&cache_started, memory_order_relaxed)) return;
    atomic_store_explicit(&cache_started, true, memory_order_release);
    sceKernelSignalSema(preload_wake, 1);
}

void smbita_disc_cache_phase(const char *mode) {
    unsigned phase=mode && !strcmp(mode,"MD_GAME");
    if(atomic_exchange_explicit(&cache_phase,phase,memory_order_relaxed)!=phase && preload_wake>=0)
        sceKernelSignalSema(preload_wake,1);
}

void smbita_disc_cache_story_begin(void) {
    if (preload_thread >= 0 && !atomic_exchange_explicit(&story_audio_requested, true, memory_order_relaxed))
        sceKernelSignalSema(preload_wake, 1);
}

bool smbita_disc_cache_available(ISOArchive *archive,int index,uint32_t size) {
    if(archive!=cache_archive) return false;
    for(unsigned i=0;i<cache_count;++i)
        if(cache[i].index==index && cache[i].size==size)
            return atomic_load_explicit(&cache[i].published,memory_order_acquire)==size;
    return false;
}

/* Immutable buffers stay allocated until worker shutdown: phase changes only
 * change priority, never ownership or a reader's storage. */
static CachedAsset *disc_cache_next(void) {
    unsigned phase=atomic_load_explicit(&cache_phase,memory_order_relaxed);
    const int story = atomic_load_explicit(&story_audio_requested, memory_order_relaxed);
    const int started = atomic_load_explicit(&cache_started,memory_order_acquire);
    const unsigned order[] = {CACHE_STARTUP, 2, phase, phase ^ 1u};
    for (unsigned pass = 0; pass < sizeof order / sizeof order[0]; ++pass) {
        if (pass && (!started || (pass == 1 && !story))) continue;
        for (unsigned i = 0; i < cache_count; ++i) {
            CachedAsset *asset = &cache[i];
            if (!asset->failed && asset->phase == order[pass] &&
                atomic_load_explicit(&asset->published,memory_order_relaxed) < asset->size) return asset;
        }
    }
    return NULL;
}

static bool is_dsp_stream(const ISOArchive *archive, int index) {
    const char *name = iso_entry_name(archive, index);
    if (!name) return false;
    size_t n = strlen(name);
    if (n < 4u) return false;
    const char *ext = name + n - 4u;
    return ext[0] == '.' &&
           (ext[1] == 'd' || ext[1] == 'D') &&
           (ext[2] == 's' || ext[2] == 'S') &&
           (ext[3] == 'p' || ext[3] == 'P');
}

/* Match sound.c's DSP nibble addresses and 32-byte rounding. Read the raw
 * header before the DVD callback swaps it. Only the game thread owns these
 * fields. The reader thread continues to see ordinary file ranges. */
static uint32_t stream_dsp_offset(const unsigned char *p) {
    uint32_t nibble = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
                      ((uint32_t)p[2] << 8) | p[3];
    return 0x60u + ((nibble >> 1) & ~31u);
}

void smbita_disc_stream_header(ISOArchive *archive, int index, const void *header) {
    if (archive != cache_archive || !header || !is_dsp_stream(archive, index)) return;
    const ISOFileEntry *entry = iso_get_file(archive, index);
    const unsigned char *p = header;
    if (!entry || entry->size < 0x60u || !(p[12] || p[13])) return;
    uint32_t start = stream_dsp_offset(p + 16), end = stream_dsp_offset(p + 20);
    if (start >= end || end > entry->size) return;
    unsigned count = sizeof stream_loops / sizeof stream_loops[0];
    unsigned i = 0;
    while (i < count && (!stream_loops[i].end || stream_loops[i].index != index)) ++i;
    if (i == count) i = stream_loop_next++ % count;
    stream_loops[i] = (StreamLoop){index, start, end};
    for (unsigned s = 0; s < STREAM_SLOTS; ++s) {
        StreamSlot *slot = &stream_slots[s];
        if (slot->index != index) continue;
        slot->loop_start = start;
        slot->loop_end = end;
        slot->at_wrap = false;
    }
}

static void stream_schedule_half(StreamSlot *slot, unsigned hidx, int index,
                                 const ISOFileEntry *entry, uint32_t base) {
    if (!entry || base >= entry->size) return;
    StreamHalf *h = &slot->half[hidx];
    if (!h->data) return;
    if (atomic_load_explicit(&h->state, memory_order_acquire) == HALF_FILLING) return;
    h->index = index;
    h->base = base;
    h->valid = 0;
    h->file_size = entry->size;
    /* Don't leave a tiny last chunk that would be consumed in the same
     * audio tick as the wrap. Split the last pair of reads evenly. */
    if (slot->loop_end > base) {
        uint32_t left = slot->loop_end - base;
        if (left > STREAM_HALF_BYTES && left < STREAM_HALF_BYTES * 3u / 2u)
            h->file_size = base + ((left / 2u + 31u) & ~31u);
    }
    h->image_offset = entry->offset;
    atomic_store_explicit(&h->state, HALF_FILLING, memory_order_release);
    if (preload_wake >= 0) sceKernelSignalSema(preload_wake, 1);
}

static StreamHalf *stream_ready_at(StreamSlot *slot, int index, uint32_t offset) {
    for (unsigned i = 0; i < 2u; ++i) {
        StreamHalf *half = &slot->half[i];
        if (atomic_load_explicit(&half->state, memory_order_acquire) == HALF_READY &&
            half->index == index && offset >= half->base && offset - half->base < half->valid)
            return half;
    }
    return NULL;
}

static bool stream_cache_copy(ISOArchive *archive, int index, uint32_t offset,
                              uint32_t length, void *dest) {
    if (preload_thread < 0 || length == 0u || length > STREAM_HALF_BYTES / 2u) return false;
    if (!is_dsp_stream(archive, index)) return false;
    const ISOFileEntry *entry = iso_get_file(archive, index);
    if (!entry || entry->is_directory || !entry->size) return false;
    uint32_t available = offset < entry->size ? entry->size - offset : 0;
    uint32_t bytes = length < available ? length : available;
    if (!bytes) {
        memset(dest, 0, length);
        return true;
    }

    StreamSlot *slot = NULL;
    for (unsigned s = 0; s < STREAM_SLOTS; ++s) {
        if (stream_slots[s].index == index) { slot = &stream_slots[s]; break; }
    }
    if (!slot) {
        slot = &stream_slots[0];
        for (unsigned s = 1; s < STREAM_SLOTS; ++s) {
            if (stream_slots[s].lru < slot->lru) slot = &stream_slots[s];
        }
        slot->index = index;
        slot->loop_start = slot->loop_end = 0;
        slot->at_wrap = false;
        for (unsigned i = 0; i < sizeof stream_loops / sizeof stream_loops[0]; ++i) {
            if (stream_loops[i].end && stream_loops[i].index == index) {
                slot->loop_start = stream_loops[i].start;
                slot->loop_end = stream_loops[i].end;
                break;
            }
        }
    }
    slot->lru = ++stream_lru_clock;

    StreamHalf *first = stream_ready_at(slot, index, offset);
    bool wrap = slot->at_wrap && offset == slot->loop_start;
    slot->at_wrap = slot->loop_end && offset + bytes == slot->loop_end;
    if (wrap && smbita_load_prof_enabled) {
        char line[160];
        int n = snprintf(line, sizeof line, "DSP_LOOP file=%.64s offset=%u bytes=%u ready=%d",
                         iso_entry_name(archive, index), offset, bytes,
                         first && bytes <= first->valid - (offset - first->base));
        if (n > 0 && (size_t)n < sizeof line) smbita_frame_log_submit(line, (size_t)n);
    }
    if (first) {
        uint32_t first_pos = offset - first->base;
        uint32_t first_bytes = first->valid - first_pos;
        if (first_bytes > bytes) first_bytes = bytes;
        uint32_t second_bytes = bytes - first_bytes;
        uint32_t second_offset = offset + first_bytes;
        StreamHalf *second = second_bytes ? stream_ready_at(slot, index, second_offset) : NULL;
        if (!second_bytes || (second && second_bytes <= second->valid - (second_offset - second->base))) {
            memcpy(dest, first->data + first_pos, first_bytes);
            if (second_bytes)
                memcpy((unsigned char *)dest + first_bytes,
                       second->data + (second_offset - second->base), second_bytes);
            if (bytes < length) memset((unsigned char *)dest + bytes, 0, length - bytes);
            StreamHalf *last = second_bytes ? second : first;
            uint32_t next_base = last->base + last->valid;
            if (slot->loop_end && next_base >= slot->loop_end && last->base < slot->loop_end) {
                if (slot->loop_start >= last->base) return true;
                next_base = slot->loop_start;
            }
            if (next_base < entry->size) {
                unsigned other_index = (unsigned)(last - slot->half) ^ 1u;
                StreamHalf *other = &slot->half[other_index];
                int ost = atomic_load_explicit(&other->state, memory_order_acquire);
                if (!(ost != HALF_EMPTY && other->index == index && other->base == next_base)) {
                    stream_schedule_half(slot, other_index, index, entry, next_base);
                }
            }
            return true;
        }
    }

    /* Miss: schedule background read-ahead starting right after this read */
    uint32_t ahead = offset + bytes;
    if (ahead < entry->size) {
        for (unsigned hidx = 0; hidx < 2u; ++hidx) {
            StreamHalf *h = &slot->half[hidx];
            int st = atomic_load_explicit(&h->state, memory_order_acquire);
            if (st == HALF_FILLING && h->index == index && h->base == ahead) return false;
        }
        for (unsigned hidx = 0; hidx < 2u; ++hidx) {
            if (atomic_load_explicit(&slot->half[hidx].state, memory_order_acquire) != HALF_FILLING) {
                stream_schedule_half(slot, hidx, index, entry, ahead);
                break;
            }
        }
    }
    return false;
}

static bool disc_asset_copy(ISOArchive *archive, int index, uint32_t offset,
                            uint32_t length, void *dest) {
    if (archive != cache_archive || !dest) return false;
    for (unsigned i = 0; i < cache_count; ++i) {
        const CachedAsset *asset = &cache[i];
        if (asset->index != index) continue;
        uint32_t available = offset < asset->size ? asset->size - offset : 0;
        uint32_t bytes = length < available ? length : available;
        if (bytes) {
            uint32_t published = atomic_load_explicit(&asset->published, memory_order_acquire);
            if (offset > published || bytes > published - offset) return false;
            memcpy(dest, asset->data + offset, bytes);
        }
        if (bytes < length) memset((unsigned char *)dest + bytes, 0, length - bytes);
        return true;
    }
    return false;
}

bool smbita_disc_cache_copy(ISOArchive *archive, int index, uint32_t offset,
                            uint32_t length, void *dest) {
    if (archive != cache_archive || !dest) return false;
    return disc_asset_copy(archive, index, offset, length, dest) ||
           stream_cache_copy(archive, index, offset, length, dest);
}

unsigned smbita_disc_cache_ready_bytes(void) {
    return atomic_load_explicit(&cache_ready_bytes, memory_order_relaxed);
}

static int preload_worker(SceSize argc, void *argv) {
    (void)argc;
    (void)argv;
    while (!atomic_load_explicit(&preload_quit, memory_order_acquire)) {
        CachedAsset *next=NULL;
        if (atomic_load_explicit(&preload_state, memory_order_acquire) == PRELOAD_PENDING) {
            uint64_t started = sceKernelGetSystemTimeWide();
            /* The producer of stream requests owns the slot metadata. The
             * worker may read immutable assets while servicing disc loads. */
            request.succeeded = disc_asset_copy(request.archive, request.index, request.offset,
                                                request.length, request.data);
            if (!request.succeeded)
                request.succeeded=smbita_game_data_read(request.archive,request.index,request.offset,request.length,request.data);
            if (!request.succeeded) {
                int got = request.file_bytes
                    ? sceIoPread(preload_fd, request.data, request.file_bytes, request.image_offset)
                    : 0;
                request.succeeded = got == (int)request.file_bytes;
                if (request.succeeded) {
                    memset(request.data + request.file_bytes, 0, request.length - request.file_bytes);
                }
            }
            request.elapsed_us = sceKernelGetSystemTimeWide() - started;
            atomic_store_explicit(&preload_state, PRELOAD_DONE, memory_order_release);
        } else {
            StreamHalf *sh = NULL;
            for (unsigned s = 0; s < STREAM_SLOTS && !sh; ++s) {
                for (unsigned h = 0; h < 2u; ++h) {
                    if (atomic_load_explicit(&stream_slots[s].half[h].state, memory_order_acquire) == HALF_FILLING) {
                        sh = &stream_slots[s].half[h];
                        break;
                    }
                }
            }
            if (sh) {
                uint32_t avail = sh->base < sh->file_size ? sh->file_size - sh->base : 0;
                uint32_t want = avail < STREAM_HALF_BYTES ? avail : STREAM_HALF_BYTES;
                int got = want ? sceIoPread(preload_fd, sh->data, want, sh->image_offset + sh->base) : 0;
                if (got > 0) {
                    sh->valid = (uint32_t)got;
                    atomic_store_explicit(&sh->state, HALF_READY, memory_order_release);
                } else {
                    sh->valid = 0;
                    atomic_store_explicit(&sh->state, HALF_EMPTY, memory_order_release);
                }
            } else if ((next = disc_cache_next())) {
                CachedAsset *asset = next;
                if (!asset->data) asset->data = malloc(asset->size);
                if (!asset->data) {
                    asset->failed = true;
                    continue;
                }
                uint32_t offset = atomic_load_explicit(&asset->published, memory_order_relaxed);
                uint32_t bytes = asset->size - offset;
                if (bytes > DISC_CACHE_CHUNK) bytes = DISC_CACHE_CHUNK;
                int got = sceIoPread(preload_fd, asset->data + offset, bytes, asset->offset + offset);
                if (got == (int)bytes) {
                    atomic_store_explicit(&asset->published, offset + bytes, memory_order_release);
                    atomic_fetch_add_explicit(&cache_ready_bytes, bytes, memory_order_relaxed);
                }
                if (got != (int)bytes) asset->failed=true;
            } else if (sceKernelWaitSema(preload_wake, 1, NULL) < 0) {
                break;
            }
        }
    }
    return 0;
}

bool smbita_disc_preload_start(const char *iso_path) {
    preload_fd = sceIoOpen(iso_path, SCE_O_RDONLY, 0);
    if (preload_fd < 0) return false;
    disc_cache_init(platform_get_iso_archive());
    smbita_game_data_open(cache_archive);
    atomic_store(&preload_state, PRELOAD_IDLE);
    atomic_store(&preload_quit, 0);
    preload_wake = sceKernelCreateSema("SMBITA disc wake", 0, 0, 1, NULL);
    if (preload_wake >= 0) {
        preload_thread = sceKernelCreateThread("SMBITA disc preload", preload_worker,
                                                0x80, 32768, 0, 0, NULL);
        if (preload_thread >= 0 && sceKernelStartThread(preload_thread, 0, NULL) >= 0) return true;
        if (preload_thread >= 0) sceKernelDeleteThread(preload_thread);
        sceKernelDeleteSema(preload_wake);
    }
    sceIoClose(preload_fd);
    smbita_game_data_close();
    disc_cache_clear();
    preload_fd = preload_wake = preload_thread = -1;
    return false;
}

bool smbita_disc_preload_submit(ISOArchive *archive, int index, uint32_t offset,
                              uint32_t length, void *dest, struct DiscFileInfo *file,
                              SmbitaDiscCallback callback) {
    if (preload_thread < 0 || !dest || length > PRELOAD_CHUNK_BYTES ||
        atomic_load_explicit(&preload_state, memory_order_acquire) != PRELOAD_IDLE) return false;
    const ISOFileEntry *entry = iso_get_file(archive, index);
    if (!entry || entry->is_directory || iso_archive_is_gamedata(archive)) return false;
    uint32_t available = offset < entry->size ? entry->size - offset : 0;
    request.archive = archive;
    request.index = index;
    request.offset = offset;
    request.length = length;
    request.file_bytes = length < available ? length : available;
    request.image_offset = (SceOff)entry->offset + offset;
    request.dest = dest;
    request.file = file;
    request.callback = callback;
    atomic_store_explicit(&preload_state, PRELOAD_PENDING, memory_order_release);
    /* A full semaphore means a wake is already pending. */
    sceKernelSignalSema(preload_wake, 1);
    return true;
}

void smbita_disc_preload_poll(void) {
    if (atomic_load_explicit(&preload_state, memory_order_acquire) != PRELOAD_DONE) return;
    int result = (int)request.length;
    if (request.succeeded) {
        memcpy(request.dest, request.data, request.length);
    } else if (iso_file_read_at(request.archive, request.index, request.offset,
                                 request.length, request.dest) < 0) {
        result = -1;
    }
    smbita_load_prof_preload(request.elapsed_us, !request.succeeded);
    atomic_store_explicit(&preload_state, PRELOAD_IDLE, memory_order_release);
    request.callback(result, request.file);
}

void smbita_disc_preload_stop(void) {
    if (preload_thread < 0) return;
    atomic_store_explicit(&preload_quit, 1, memory_order_release);
    sceKernelSignalSema(preload_wake, 1);
    sceKernelWaitThreadEnd(preload_thread, NULL, NULL);
    sceKernelDeleteThread(preload_thread);
    smbita_game_data_close();
    sceKernelDeleteSema(preload_wake);
    sceIoClose(preload_fd);
    disc_cache_clear();
    preload_fd = preload_wake = preload_thread = -1;
}

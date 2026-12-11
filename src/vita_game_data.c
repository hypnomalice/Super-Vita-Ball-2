#include "vita_disc_preload.h"
#include "gamedata.h"
#include "iso.h"
#include <psp2/io/fcntl.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { uint32_t source, size, offset, crc; } PackFile;
static PackFile *files;
static atomic_int *verified;
static unsigned count;
static SceUID fd = -1;
static ISOArchive *owner;
static atomic_uint hits, bytes;

void smbita_game_data_close(void) {
    if (fd >= 0) {
        printf("SMBITA data pack: %u reads, %u bytes\n", atomic_load(&hits), atomic_load(&bytes));
        sceIoClose(fd);
    }
    free(files);
    free(verified);
    files = NULL;
    verified = NULL;
    owner = NULL;
    count = 0;
    fd = -1;
}

void smbita_game_data_open(ISOArchive *archive) {
    if (!archive || iso_archive_is_gamedata(archive)) return;
    fd = sceIoOpen("ux0:data/SMBITA/main-game.sdp", SCE_O_RDONLY, 0);
    if (fd < 0) return;
    uint32_t h[5];
    const GCDiscHeader *disc = iso_archive_header(archive);
    if (!disc || memcmp(disc, "GM2E8P", 6) || sceIoRead(fd, h, sizeof h) != sizeof h ||
        memcmp(h, "SDP1", 4) || !h[2] || h[2] > 2048 ||
        h[3] < sizeof h + h[2]*sizeof(PackFile) || sceIoLseek(fd, 0, SCE_SEEK_END) != h[3])
        goto fail;
    unsigned fst_size = __builtin_bswap32(disc->fst_size);
    if (!fst_size || fst_size > 0x1000000u) goto fail;
    void *fst = malloc(fst_size);
    if (!fst) goto fail;
    int match = iso_read_raw(archive, __builtin_bswap32(disc->fst_offset), fst_size, fst) &&
                gd_crc32(0, fst, fst_size) == h[1];
    free(fst);
    if (!match) goto fail;
    files = malloc(h[2]*sizeof *files);
    verified = calloc(h[2], sizeof *verified);
    unsigned table_bytes = h[2]*sizeof *files;
    if (!files || !verified || sceIoPread(fd, files, table_bytes, sizeof h) != (int)table_bytes ||
        gd_crc32(0, files, table_bytes) != h[4]) goto fail;
    for (unsigned i=0; i<h[2]; ++i) {
        if (files[i].offset < sizeof h + table_bytes || files[i].offset > h[3] ||
            files[i].size > h[3]-files[i].offset ||
            (i && files[i-1].source >= files[i].source)) goto fail;
        atomic_init(verified+i, 0);
    }
    owner = archive;
    count = h[2];
    atomic_store(&hits, 0);
    atomic_store(&bytes, 0);
    printf("SMBITA data pack: %u files ready\n", count);
    return;
fail:
    smbita_game_data_close();
}

static int find_entry(ISOArchive *arc, int index) {
    if (!owner || arc != owner) return -1;
    const ISOFileEntry *entry = iso_get_file(arc, index);
    if (!entry || entry->is_directory) return -1;
    unsigned lo=0, hi=count;
    while (lo<hi) {
        unsigned mid=lo+(hi-lo)/2;
        if (files[mid].source < entry->offset) lo=mid+1;
        else hi=mid;
    }
    return lo<count && files[lo].source==entry->offset && files[lo].size==entry->size ? (int)lo : -1;
}

bool smbita_game_data_has(ISOArchive *arc, int index) {
    int id=find_entry(arc,index);
    return id >= 0 && atomic_load(verified+id) >= 0;
}

bool smbita_game_data_read(ISOArchive *arc, int index, unsigned offset, unsigned length, void *dest) {
    int id = find_entry(arc,index);
    if (!dest || id < 0) return false;
    int state = atomic_load(verified+id);
    if (state<0) return false;
    const PackFile *entry = files+id;
    unsigned available = offset < entry->size ? entry->size-offset : 0;
    unsigned n = length < available ? length : available;
    /* An unverified short request can use the original disc immediately.
     * Verifying megabytes to return a small header stalls both IO clients. */
    if (!state && (offset || n!=entry->size)) return false;
    if (n && sceIoPread(fd,dest,n,(SceOff)entry->offset+offset) != (int)n) return false;
    if (!state) {
        uint32_t crc = gd_crc32(0,dest,n);
        atomic_store(verified+id,crc==entry->crc ? 1 : -1);
        if (crc!=entry->crc) return false;
    }
    if (n<length) memset((char *)dest+n,0,length-n);
    atomic_fetch_add(&hits,1);
    atomic_fetch_add(&bytes,n);
    return true;
}

unsigned smbita_game_data_bytes(void) { return atomic_load(&bytes); }

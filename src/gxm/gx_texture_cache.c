#include "gx_texture_cache.h"
#include "gx_texture_cache_version.h"
#include "gx_texture_mips.h"
#include "vita_config.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __vita__
#include <psp2/io/dirent.h>
#endif

typedef struct {
    unsigned char *data;
    const SmbitaPreparedTexture *entries;
    unsigned count, bytes;
} TextureBank;

static TextureBank startup_bank, stage_bank;
static unsigned texture_stage;
unsigned smbita_texture_cache_hits,smbita_texture_cache_misses,smbita_texture_cache_bytes;
#ifdef __vita__
static int stage_dir_scanned;
static unsigned char stage_bank_present[1000];

static void scan_stage_texture_banks(void) {
    memset(stage_bank_present, 0, sizeof stage_bank_present);
    SceUID dfd = sceIoDopen(SMBITA_DATA_DIR);
    if (dfd >= 0) {
        SceIoDirent ent;
        memset(&ent, 0, sizeof ent);
        while (sceIoDread(dfd, &ent) > 0) {
            const char *n = ent.d_name;
            if (n[0] == 't' && n[1] == 'e' && n[2] == 'x' && n[3] == '-' &&
                n[4] >= '0' && n[4] <= '9' && n[5] >= '0' && n[5] <= '9' &&
                n[6] >= '0' && n[6] <= '9' &&
                n[7] == '.' && n[8] == 'g' && n[9] == 't' && n[10] == 'c' && n[11] == '\0') {
                unsigned s = (unsigned)(n[4] - '0') * 100u +
                             (unsigned)(n[5] - '0') * 10u +
                             (unsigned)(n[6] - '0');
                if (s && s < 1000u) stage_bank_present[s] = 1;
            }
            memset(&ent, 0, sizeof ent);
        }
        sceIoDclose(dfd);
    }
    stage_dir_scanned = 1;
}
#endif

size_t smbita_texture_source_bytes(unsigned w,unsigned h,unsigned fmt) {
    if(!w || !h || w>4096 || h>4096 || (fmt>6 && fmt!=14)) return 0;
    unsigned tw=(fmt<=2 || fmt==14)?8:4,th=(fmt==0 || fmt==14)?8:4;
    return (size_t)((w+tw-1)/tw)*((h+th-1)/th)*(fmt==6?64:32);
}
uint32_t smbita_texture_fingerprint(const void *data,size_t bytes) {
    const unsigned char *p=data;uint32_t h=2166136261u;
    /* Load-time index only. A hit additionally compares EVERY source byte. */
    while(bytes>=4) {uint32_t v;memcpy(&v,p,4);h=(h^v)*16777619u;p+=4;bytes-=4;}
    while(bytes--) h=(h^*p++)*16777619u;
    return h;
}
static uint32_t word(const void *p) {uint32_t n;memcpy(&n,p,4);return n;}

static void clear_bank(TextureBank *bank) {
    free(bank->data);
    *bank = (TextureBank){0};
}

static void load_bank(TextureBank *bank, const char *path, unsigned limit) {
    FILE *f=fopen(path,"rb");if(!f)return;
    unsigned char header[32];
    if(fread(header,1,sizeof header,f)!=sizeof header || memcmp(header,"GTC1",4) ||
       word(header+12)!=SMBITA_TEXTURE_CACHE_VERSION_LO || word(header+16)!=SMBITA_TEXTURE_CACHE_VERSION_HI) {fclose(f);return;}
    unsigned n=word(header+4),bytes=word(header+8);
    if(!n || n>4096 || bytes>limit || bytes<32+n*sizeof(SmbitaPreparedTexture)) {fclose(f);return;}
    unsigned char *data=malloc(bytes);if(!data){fclose(f);return;}
    memcpy(data,header,32);
    int ok=fread(data+32,1,bytes-32,f)==bytes-32 && fgetc(f)==EOF;fclose(f);
    if(ok) ok=smbita_texture_fingerprint(data+32,bytes-32)==word(header+20);
    const SmbitaPreparedTexture *e=(const SmbitaPreparedTexture *)(data+32);
    unsigned prefix=32+n*sizeof *e;
    for(unsigned i=0;ok && i<n;++i) {
        const SmbitaPreparedTexture *t=e+i;
        unsigned bpp=t->format==2?4:2,mips=1;
        size_t expected=t->mips>1?smbita_rgb565_mip_bytes(t->out_width,t->out_height,&mips):
            (size_t)t->stride*t->out_height*bpp;
        unsigned down=t->mipmap && t->width>=256 && t->height>=256 && !(t->width&1) && !(t->height&1);
        ok=(!i || e[i-1].hash<=t->hash) && t->raw_bytes==smbita_texture_source_bytes(t->width,t->height,t->gx_format) &&
           t->out_width==(t->width>>down) && t->out_height==(t->height>>down) && t->mipmap<=1 &&
           t->format<=2 && t->swizzled<=1 && t->min_alpha<=255 && t->mips>=1 && t->mips<=13 &&
           t->stride==(t->swizzled?t->out_width:((t->out_width+15)&~15u)) &&
           (t->mips==1 || (!t->format && !t->swizzled && t->mips==mips)) && expected==t->data_bytes &&
           t->raw_offset>=prefix && t->raw_offset<=bytes && t->raw_bytes<=bytes-t->raw_offset &&
           t->data_offset>=prefix && t->data_offset<=bytes && t->data_bytes<=bytes-t->data_offset &&
           (!t->swizzled || (!(t->out_width&(t->out_width-1)) && !(t->out_height&(t->out_height-1))));
    }
    if(!ok){free(data);return;}
    *bank = (TextureBank){data, e, n, bytes};
}
void smbita_texture_cache_stop(void) {
    clear_bank(&startup_bank);
    clear_bank(&stage_bank);
    texture_stage = 0;
    smbita_texture_cache_bytes = 0;
#ifdef __vita__
    stage_dir_scanned = 0;
#endif
}

void smbita_texture_cache_start(const char *path) {
    smbita_texture_cache_stop();
    load_bank(&startup_bank, path, SMBITA_TEXTURE_CACHE_LIMIT);
#ifdef __vita__
    scan_stage_texture_banks();
#endif
    smbita_texture_cache_bytes = startup_bank.bytes;
}

void smbita_texture_cache_stage(unsigned stage) {
    if (stage == texture_stage) return;
    texture_stage = stage;
    clear_bank(&stage_bank);
    if (stage && stage <= 999) {
#ifdef __vita__
        if (!stage_dir_scanned) scan_stage_texture_banks();
        if (!stage_bank_present[stage]) {
            smbita_texture_cache_bytes = startup_bank.bytes;
            return;
        }
#endif
        char path[80];
        snprintf(path, sizeof path, SMBITA_DATA_DIR "/tex-%03u.gtc", stage);
        load_bank(&stage_bank, path, SMBITA_STAGE_TEXTURE_CACHE_LIMIT);
    }
    smbita_texture_cache_bytes = startup_bank.bytes + stage_bank.bytes;
}

static const SmbitaPreparedTexture *find_texture(const TextureBank *bank, uint32_t hash,
        const void *raw, size_t bytes, unsigned w, unsigned h, unsigned fmt, unsigned mip) {
    unsigned lo = 0, hi = bank->count;
    while (lo < hi) {
        unsigned mid = lo + (hi - lo) / 2;
        if (bank->entries[mid].hash < hash) lo = mid + 1;
        else hi = mid;
    }
    for (unsigned i = lo; i < bank->count && bank->entries[i].hash == hash; ++i) {
        const SmbitaPreparedTexture *e = bank->entries + i;
        if(e->width==w && e->height==h && e->gx_format==fmt && e->mipmap==!!mip && e->raw_bytes==bytes &&
           !memcmp(raw,bank->data+e->raw_offset,bytes)) return e;
    }
    return NULL;
}

const SmbitaPreparedTexture *smbita_texture_cache_find(const void *raw,unsigned w,unsigned h,unsigned fmt,unsigned mip) {
    if ((!startup_bank.data && !stage_bank.data) || !raw) return NULL;
    size_t bytes = smbita_texture_source_bytes(w,h,fmt);
    if (!bytes) return NULL;
    uint32_t hash = smbita_texture_fingerprint(raw, bytes);
    const SmbitaPreparedTexture *entry = find_texture(&stage_bank, hash, raw, bytes, w, h, fmt, mip);
    if (!entry) entry = find_texture(&startup_bank, hash, raw, bytes, w, h, fmt, mip);
    if (entry) ++smbita_texture_cache_hits;
    else ++smbita_texture_cache_misses;
    return entry;
}

const void *smbita_texture_cache_data(const SmbitaPreparedTexture *entry) {
    /* Entry pointers are used immediately by the main-thread texture uploader. */
    uintptr_t offset = (uintptr_t)entry - (uintptr_t)stage_bank.entries;
    const TextureBank *bank = offset < stage_bank.count * sizeof *entry ? &stage_bank : &startup_bank;
    return bank->data + entry->data_offset;
}

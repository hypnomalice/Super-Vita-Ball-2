#ifndef SMBITA_GX_TEXTURE_CACHE_H
#define SMBITA_GX_TEXTURE_CACHE_H
#include <stddef.h>
#include <stdint.h>
#define SMBITA_TEXTURE_CACHE_LIMIT (8u*1024u*1024u)
#define SMBITA_STAGE_TEXTURE_CACHE_LIMIT (4u*1024u*1024u)
/* Little endian, fixed-width disk ABI. GPU enum values never enter the file. */
typedef struct {
    uint32_t hash,raw_bytes,width,height,gx_format,mipmap;
    uint32_t out_width,out_height,stride,format,mips,swizzled,min_alpha;
    uint32_t raw_offset,data_offset,data_bytes;
} SmbitaPreparedTexture;
size_t smbita_texture_source_bytes(unsigned w,unsigned h,unsigned fmt);
uint32_t smbita_texture_fingerprint(const void *data,size_t bytes);
void smbita_texture_cache_start(const char *path);
void smbita_texture_cache_stage(unsigned stage);
void smbita_texture_cache_stop(void);
const SmbitaPreparedTexture *smbita_texture_cache_find(const void *raw,unsigned w,unsigned h,unsigned fmt,unsigned mip);
const void *smbita_texture_cache_data(const SmbitaPreparedTexture *entry);
extern unsigned smbita_texture_cache_hits,smbita_texture_cache_misses,smbita_texture_cache_bytes;
#endif

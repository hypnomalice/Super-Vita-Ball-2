#ifndef SMBITA_VITA_DISC_PRELOAD_H
#define SMBITA_VITA_DISC_PRELOAD_H

#include <stdbool.h>
#include <stdint.h>

struct ISOArchive;
struct DiscFileInfo;
void smbita_game_data_open(struct ISOArchive *archive);
void smbita_game_data_close(void);
bool smbita_game_data_has(struct ISOArchive *archive, int index);
bool smbita_game_data_read(struct ISOArchive *archive, int index, unsigned offset, unsigned length, void *dest);
unsigned smbita_game_data_bytes(void);
typedef void (*SmbitaDiscCallback)(int32_t, struct DiscFileInfo *);

bool smbita_disc_preload_start(const char *iso_path);
void smbita_disc_cache_begin(void);
void smbita_disc_cache_phase(const char *main_mode);
void smbita_disc_cache_story_begin(void);
bool smbita_disc_cache_available(struct ISOArchive *archive,int index,uint32_t size);
bool smbita_disc_cache_copy(struct ISOArchive *archive, int index, uint32_t offset,
                            uint32_t length, void *dest);
void smbita_disc_stream_header(struct ISOArchive *archive, int index, const void *header);
unsigned smbita_disc_cache_ready_bytes(void);
bool smbita_disc_preload_submit(struct ISOArchive *archive, int index, uint32_t offset,
                              uint32_t length, void *dest, struct DiscFileInfo *file,
                              SmbitaDiscCallback callback);
void smbita_disc_preload_poll(void);
void smbita_disc_preload_stop(void);

#endif

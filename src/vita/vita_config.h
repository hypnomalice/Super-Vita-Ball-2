#ifndef SMBITA_VITA_CONFIG_H
#define SMBITA_VITA_CONFIG_H

/* Target PS Vita display and pacing (native 960x544). */
#define SMBITA_SCREEN_WIDTH 960
#define SMBITA_SCREEN_HEIGHT 544
#define SMBITA_TARGET_FPS 60

/* Scope: Main Game only (Story, Challenge, Practice). */
#define SMBITA_ENABLE_STORY_MODE 1
#define SMBITA_ENABLE_CHALLENGE_MODE 1
#define SMBITA_ENABLE_PRACTICE_MODE 1
#define SMBITA_ENABLE_PARTY_GAMES 0
#define SMBITA_ENABLE_EXTRAS 0

/* Local player-supplied data paths on Vita. */
#define SMBITA_DATA_DIR "ux0:data/SMBITA"
#define SMBITA_ASSETS_DIR "ux0:data/SMBITA/assets"
#define SMBITA_SAVE_DIR "ux0:data/SMBITA/saves"
#define SMBITA_LOG_PATH "ux0:data/SMBITA/boot.log"

#include <stdio.h>
FILE *smbita_open_setting_paths(const char *override_path, const char *default_path);
#define smbita_open_setting(name) \
    smbita_open_setting_paths(SMBITA_DATA_DIR "/" name, "app0:/settings/" name)

#endif /* SMBITA_VITA_CONFIG_H */

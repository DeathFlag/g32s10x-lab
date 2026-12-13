#ifndef USB_DISPLAY_LIBRARY_H
#define USB_DISPLAY_LIBRARY_H
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "ui/core/hub_music.h"

#define MUSIC_ROOT "/mscblk1p0/THEHUB"
#define MUSIC_MAX_LRC (48U*1024U)
#define MUSIC_MAX_ART (192U*1024U)
#define MUSIC_MAX_TICKS 6000U
#define MUSIC_HISTORY 16U
typedef struct {
    uint32_t id;
    const uint32_t *keys;
    unsigned count;
} music_index_t;
typedef struct {
    uint32_t id,at;
    unsigned score,other;
} music_match_t;
typedef struct {int16_t channel[2][768];uint32_t tick,epoch,at;unsigned peak[2];} music_window_t;
music_match_t music_search(const music_index_t *,unsigned,const uint32_t *);
music_match_t music_follow(const music_index_t *,unsigned,const uint32_t *,music_match_t);
uint32_t music_key(music_window_t *);
unsigned music_parse_lrc(char *text,hub_verse_t *rows,unsigned limit);
#ifdef HUB_LOCAL_MUSIC
void hub_library_start(void);
int hub_library_command(int,char **);
void hub_library_frame(int left,int right);
void hub_library_commit(uint32_t now);
void hub_library_gap(void);
void hub_library_tick(uint32_t now,bool page,unsigned rotation);
void hub_library_action(unsigned action);
void hub_library_status(void);
typedef struct {
    uint32_t session,generation,id;
    uint8_t *jpeg;
    char *lrc;
    size_t jpeg_size,lrc_size;
    unsigned want;
} hub_download_t;
int hub_catalog_fetch(uint32_t id,hub_download_t *ram);
bool hub_catalog_online(void);
unsigned hub_sync_receive(const uint8_t *data,uint32_t size,uint32_t now);
void hub_sync_clear(void);
int hub_sync_bands(uint8_t *levels,uint32_t now);
int hub_radio_start(void);
int hub_save_file(const char *path,const void *p,size_t n);
#endif
#endif

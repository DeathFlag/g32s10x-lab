#ifndef HUB_MUSIC_H
#define HUB_MUSIC_H

#include "hub_ui.h"

#define HUB_MUSIC_TYPE 0x70U
#define HUB_MUSIC_LIMIT (3U*1024U*1024U)
#define HUB_MUSIC_LINES 256U
#define HUB_MUSIC_JPEG_LIMIT (160U*1024U)

/* The RX owner serializes packet handling, decoding, rendering and release. */
/* A failed decoder leaves the caller's RGB565 data untouched. */
typedef bool (*hub_music_decode_t)(const uint8_t *,uint32_t,uint16_t *,void *);

typedef struct {uint32_t at; const char *text;} hub_verse_t;
/* All pointers belong to the media worker. The UI borrows them for one tick. */
typedef struct {
    uint32_t id,pos_ms,length_ms,revision;
    bool synced,playing,clock_valid;
    uint8_t spectrum_source;
    int offset_ms;
    unsigned opacity,count,confidence;
    const char *title,*artist;
    const hub_verse_t *verses;
    const uint16_t *background;
} hub_local_song_t;
void hub_music_local(const hub_local_song_t *);
void hub_music_invalidate(void);
typedef struct {
    uint32_t revision, elapsed_sec, duration_sec;
    int32_t scroll;
    int16_t line;
    uint16_t progress;
    uint8_t rotation, brightness, pressed, status, message;
    uint8_t bars[HUB_SPECTRUM_BANDS], peaks[HUB_SPECTRUM_BANDS];
    bool backdrop, playing, ready,local,synced;
} hub_music_frame_t;

void hub_music_reset(void);
bool hub_music_receive(const uint8_t *,uint32_t size,uint32_t now,hub_music_decode_t,void *);
uint32_t hub_music_sequence(void);
uint32_t hub_music_memory(void);
uint32_t hub_music_errors(void);
bool hub_music_host_spectrum(uint8_t *,uint32_t now);
int hub_music_buttons(const hub_ui_t *,hub_button_t out[16]);
void hub_music_prepare(const hub_ui_t *,uint32_t now,hub_music_frame_t *);
bool hub_music_changed(const hub_music_frame_t *,const hub_music_frame_t *);
bool hub_music_render_frame(const hub_ui_t *,uint16_t *,const hub_music_frame_t *,const hub_music_frame_t *);
void hub_music_render(const hub_ui_t *,uint16_t *,uint32_t now);

#ifdef HUB_MUSIC_TEST
void hub_music_test_sprite(const hub_ui_t *,uint16_t *,int y,int y0,int y1,unsigned opacity,uint32_t color);
#endif
#endif

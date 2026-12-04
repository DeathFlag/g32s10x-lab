#ifndef ANIME_BOARD_H
#define ANIME_BOARD_H
#define ANIME_DIR "/mscblk1p0/anime"
#define ANIMA_DIR "/mscblk1p0/anima"
#define SDXS_DIR "/mscblk1p0/sdxs"
int anime_claim(void);
void anime_release(void);
void anime_usb_start(void);
void anime_refresh_assets(void);
int anime_benchmark(void);
int anime_build_panels(void);
int anima_build_panels(void);
void anime_sd_tune(void);
void anime_register_sd_window(void);
void anime_register_text_storage(void);
void anime_register_gallery_hash(void);
void anime_tune_pointwise(void);
int anime_prompt(const char *root,const char *input,char *output,unsigned capacity);
#endif

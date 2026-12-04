#ifndef ANIME_IME_H
#define ANIME_IME_H

#include <stdint.h>

#define ANIME_IME_KEYS 48
#define ANIME_IME_PAGE 3

typedef struct {
    char input[ANIME_IME_KEYS+1];
    char sentence[ANIME_IME_KEYS*3+1];
    uint32_t first,exact_end,end,page,partial;
    uint8_t length,numeric,consumed;
} AnimeIme;

void anime_ime_reset(AnimeIme *ime,int numeric);
void anime_ime_add(AnimeIme *ime,char key);
void anime_ime_back(AnimeIme *ime);
void anime_ime_page(AnimeIme *ime,int direction);
unsigned anime_ime_pages(const AnimeIme *ime);
const char *anime_ime_candidate(const AnimeIme *ime,unsigned slot,unsigned *consumed);
void anime_ime_accept(AnimeIme *ime,unsigned consumed);
unsigned anime_ime_word_count(void);

#endif

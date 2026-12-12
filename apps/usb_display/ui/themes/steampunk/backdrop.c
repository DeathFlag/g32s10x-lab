#include "backdrop.h"
#include "ui/core/hub_simd.h"
#include "hub_theme_config.h"
#include <string.h>

enum { PANEL_W=480, PANEL_H=854, TILE_PIXELS=STEAM_TILE_W*STEAM_TILE_H, PALETTE_LIMIT=112 };

/* A local palette preserves exact RGB565, including the Bayer pattern.
 * A tile whose palette costs more than its pixels uses literal RGB565.
 * Offsets are in halfwords. Indexed rows are whole multiples of four bytes. */
#if HUB_THEME_BUNDLE
#include "ui/hub_theme_workspace.h"
#define backdrop hub_theme_workspace.steampunk
#else
static steam_backdrop_t backdrop;
#endif

static unsigned encode_tile(const uint16_t *pixels,unsigned rows,unsigned offset,steam_tile_t *tile)
{
    uint16_t colors[PALETTE_LIMIT];
    uint8_t slots[256],indices[TILE_PIXELS];
    memset(slots,255,sizeof(slots));
    unsigned count=0;
    for(unsigned y=0;y<rows&&count<=PALETTE_LIMIT;y++){
        const uint16_t *row=pixels+y*PANEL_W;
        uint8_t *encoded=indices+y*STEAM_TILE_W;
        for(unsigned x=0;x<STEAM_TILE_W;x++){
            uint16_t v=row[x];
            if(x>=4&&row[x-4]==v){
                encoded[x]=encoded[x-4];
                continue;
            }
            unsigned h=(((uint32_t)v*0x9e37U)>>8)&255U;
            while(slots[h]!=255U&&colors[slots[h]]!=v)h=(h+1U)&255U;
            if(slots[h]==255U){
                if(count==PALETTE_LIMIT){count++;break;}
                slots[h]=(uint8_t)count;
                colors[count++]=v;
            }
            encoded[x]=slots[h];
        }
    }
    unsigned bits=0;
    while(bits<8&&(1U<<bits)<count)bits++;
    unsigned pixels_in_tile=rows*STEAM_TILE_W;
    unsigned size=count+pixels_in_tile*bits/16U;
    bool literal=count>PALETTE_LIMIT||size>=pixels_in_tile;
    if(literal)size=pixels_in_tile;
    /* Two halfwords of padding permit the decoder's last 32-bit lookahead. */
    if(offset+size+2U>sizeof(backdrop.background)/sizeof(backdrop.background[0]))return 0;
    *tile=(steam_tile_t){.offset=offset,.colors=literal?0:count,.bits=bits};
    uint16_t *out=backdrop.background+offset;
    if(literal){
        for(unsigned y=0;y<rows;y++)
            hub_ui_copy_pixels(out+y*STEAM_TILE_W,pixels+y*PANEL_W,STEAM_TILE_W);
    }else{
        memcpy(out,colors,count*sizeof(colors[0]));
        uint8_t *code=(uint8_t *)(out+count);
        if(bits){
            unsigned word=0,filled=0;
            for(unsigned i=0;i<pixels_in_tile;i++){
                word|=(unsigned)indices[i]<<filled;
                filled+=bits;
                if(filled>=8){
                    *code++=(uint8_t)word;
                    word>>=8;
                    filled-=8;
                }
            }
        }
    }
    return size;
}

unsigned steam_backdrop_save(const uint16_t *pixels)
{
    unsigned offset=0;
    for(unsigned ty=0;ty<STEAM_TILE_ROWS;ty++){
        unsigned y=ty*STEAM_TILE_H,rows=PANEL_H-y;
        if(rows>STEAM_TILE_H)rows=STEAM_TILE_H;
        for(unsigned tx=0;tx<STEAM_TILE_COLS;tx++){
            unsigned words=encode_tile(pixels+y*PANEL_W+tx*STEAM_TILE_W,rows,offset,&backdrop.tiles[ty][tx]);
            if(!words)return 0;
            offset+=words;
        }
    }
    return offset*2U;
}

static void decode_span(uint16_t *dst,const steam_tile_t *tile,unsigned x,unsigned y,unsigned count)
{
    const uint16_t *palette=backdrop.background+tile->offset;
    if(!tile->colors){
        hub_ui_copy_pixels(dst,palette+y*STEAM_TILE_W+x,count);
    }else if(tile->bits==0){
        hub_blend_span(dst,NULL,palette[0],count,256);
    }else{
        unsigned bits=tile->bits,mask=(1U<<bits)-1U;
        const uint8_t *code=(const uint8_t *)(palette+tile->colors)+y*(STEAM_TILE_W/8)*bits;
        unsigned i=0,start=x*bits;
        /* A four-pixel group beginning on a nibble boundary fits within
         * 32 bits. The first and last clipped pixels use a short lookup. */
        for(;i<count&&((x+i)&3U);i++,start+=bits){
            const uint8_t *p=code+(start>>3);
            unsigned word=(unsigned)p[0]|(unsigned)p[1]<<8;
            dst[i]=palette[(word>>(start&7U))&mask];
        }
        for(;i+3U<count;i+=4U,start+=4U*bits){
            const uint8_t *p=code+(start>>3);
            uint32_t word=(uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;
            word>>=start&7U;
            dst[i]=palette[word&mask];
            dst[i+1]=palette[(word>>bits)&mask];
            dst[i+2]=palette[(word>>(2U*bits))&mask];
            dst[i+3]=palette[(word>>(3U*bits))&mask];
        }
        for(;i<count;i++,start+=bits){
            const uint8_t *p=code+(start>>3);
            unsigned word=(unsigned)p[0]|(unsigned)p[1]<<8;
            dst[i]=palette[(word>>(start&7U))&mask];
        }
    }
}

void steam_backdrop_copy(const hub_canvas_t *c,hub_rect_t native)
{
    _Alignas(16) uint16_t row[PANEL_W+8];
    bool opaque=c->opacity==256&&c->s->brightness==100;
    uint16_t *scaled=row+(native.x&7);
    for(int y=native.y;y<native.y+native.h;y++){
        uint16_t *out=c->p+y*PANEL_W+native.x;
        uint16_t *dst=opaque?out:scaled;
        const steam_tile_t *band=backdrop.tiles[y/STEAM_TILE_H];
        for(int x=native.x;x<native.x+native.w;){
            unsigned tx=(unsigned)x/STEAM_TILE_W,within=(unsigned)x%STEAM_TILE_W;
            int count=STEAM_TILE_W-(int)within,remaining=native.x+native.w-x;
            if(count>remaining)count=remaining;
            decode_span(dst,&band[tx],within,(unsigned)y%STEAM_TILE_H,(unsigned)count);
            x+=count;
            dst+=count;
        }
        if(!opaque){
            hub_ui_copy_brightness(scaled,scaled,(unsigned)native.w,c->s->brightness,100);
            hub_blend_span(out,scaled,0,(unsigned)native.w,c->opacity);
        }
    }
}

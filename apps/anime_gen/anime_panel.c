#include "anime_panel.h"
#include <string.h>

/* A 64-output group starts with signed input-zero-point corrections. Each
 * following K slice is exactly the aligned nibble-plane buffer the device reads. */
void an_pack_weights(uint8_t *panel,const int8_t *w,unsigned rows,unsigned depth)
{
    int32_t *correction=(int32_t *)(void *)panel;
    memset(panel,0,an_align64(rows*4));
    uint8_t *tile=panel+an_align64(rows*4);
    for(unsigned col=0;col<depth;col+=AN_PANEL_K){
        unsigned valid=depth-col<AN_PANEL_K?depth-col:AN_PANEL_K,k=an_align64(valid);
        for(unsigned h=0;h<rows;h++){
            const int8_t *from=w+(size_t)h*depth+col;
            int sum=0;
            for(unsigned ch=0;ch<k;ch+=8){
                uint8_t *dst=tile+((h/8)*(k/8)+ch/8)*64+(h%8)*4;
                if(ch>=valid){memset(dst,0,4);memset(dst+32,0x88,4);continue;}
                for(unsigned j=0;j<8;j+=2){
                    int a=from[ch+j],b=from[ch+j+1];
                    unsigned u=(unsigned)(a+128),v=(unsigned)(b+128);
                    dst[j/2]=(uint8_t)((u&15)|(v<<4));
                    dst[32+j/2]=(uint8_t)((u>>4)|(v&240));
                    sum+=a+b;
                }
            }
            correction[h]+=128*sum;
        }
        tile+=(size_t)rows*k;
    }
}

void an_pack_input_matrix(uint8_t *panel,const int8_t *source,unsigned positions,unsigned depth)
{
    for(unsigned p=0;p<positions;p+=AN_PANEL_POSITIONS){
        unsigned n=positions-p<AN_PANEL_POSITIONS?positions-p:AN_PANEL_POSITIONS;
        an_pack_input_strip(panel+(size_t)p*an_align64(depth),source+(size_t)p*depth,0,n,n,depth);
    }
}

static unsigned input_checked,input_selected,input_active;
static AnInputPolicy input_policy=AN_INPUT_AUTO;
static AnInputPackStats input_stats;

AnInputPolicy an_input_allow(AnInputPolicy policy)
{
    AnInputPolicy old=input_policy;
    input_policy=policy;
    switch(policy){
    case AN_INPUT_AUTO:input_active=input_selected;break;
    case AN_INPUT_WORDS:input_active=input_checked&15U;break;
    case AN_INPUT_TILED:input_active=input_checked&240U;break;
    default:input_active=0;break;
    }
    return old;
}

void an_input_install(unsigned checked,unsigned selected)
{
    input_checked=checked&255U;input_selected=selected&input_checked;
    an_input_allow(input_policy);
}

unsigned an_input_mask(void){return input_active;}
AnInputPackStats an_input_stats(void){return input_stats;}

/* The SDK's freestanding memcpy is a byte loop. Preserving its unaligned
 * reference path also gives us a same-firmware control. */
static inline void pack_octets(uint8_t *dst,const int8_t *src,int words)
{
    uint32_t a,b;
    if(words){
        src=__builtin_assume_aligned(src,4);
        dst=__builtin_assume_aligned(dst,4);
        __builtin_memcpy(&a,src,4);__builtin_memcpy(&b,src+4,4);
    }else{
        memcpy(&a,src,4);memcpy(&b,src+4,4);
    }
    a^=0x80808080U;b^=0x80808080U;
    if(words){
        __builtin_memcpy(dst,&a,4);__builtin_memcpy(dst+4,&b,4);
    }else{
        memcpy(dst,&a,4);memcpy(dst+4,&b,4);
    }
}

static inline void pack_panel_rows(uint8_t *tile,const int8_t *x,unsigned first,unsigned n,
                                   unsigned padded,unsigned depth,int words)
{
    unsigned whole=depth&~7U;
    for(unsigned ch=0;ch<whole;ch+=8){
        uint8_t *dst=tile+(size_t)ch*padded+(size_t)first*8;
        for(unsigned t=0;t<n;t++)
            pack_octets(dst+(size_t)t*8,x+(size_t)t*depth+ch,words);
    }
    /* Non-multiple depths use the reference path. Complete the last group
     * without reading the following source row or overwriting valid channels. */
    if(depth!=whole){
        uint8_t *dst=tile+(size_t)whole*padded+(size_t)first*8;
        for(unsigned t=0;t<n;t++){
            const int8_t *src=x+(size_t)t*depth+whole;
            for(unsigned c=0;c<8;c++)dst[(size_t)t*8+c]=c<depth-whole?((uint8_t)src[c]^0x80U):128U;
        }
    }
}

void an_pack_input_strip(uint8_t *tile,const int8_t *x,unsigned first,unsigned n,
                         unsigned positions,unsigned depth)
{
    unsigned padded=(positions+7U)&~7U;
    size_t bytes=(size_t)n*depth;
    input_stats.strips++;input_stats.bytes+=bytes;
    unsigned bit=1U<<an_input_group(n,depth);
    unsigned use=input_active&(bit|(bit<<4));
    if(use && n && depth && !(depth&7U) && !(((uintptr_t)tile|(uintptr_t)x)&3U)){
        input_stats.optimized_bytes+=bytes;
        if(use&(bit<<4)){
            input_stats.tiled_strips++;
            unsigned at=0;
            for(;n-at>=16;at+=16)
                pack_panel_rows(tile,x+(size_t)at*depth,first+at,16,padded,depth,1);
            if(at<n)pack_panel_rows(tile,x+(size_t)at*depth,first+at,n-at,padded,depth,1);
        }else{
            input_stats.word_strips++;
            pack_panel_rows(tile,x,first,n,padded,depth,1);
        }
    }else{
        pack_panel_rows(tile,x,first,n,padded,depth,0);
    }
    /* Padding belongs to the whole panel; each fragment owns its data only. */
    unsigned groups=(depth+7U)&~7U;
    if(first+n==positions && positions!=padded)
        for(unsigned ch=0;ch<groups;ch+=8)
            memset(tile+(size_t)ch*padded+(size_t)positions*8,128,(padded-positions)*8);
    if(!first && an_align64(depth)>groups)
        memset(tile+(size_t)padded*groups,128,(size_t)(an_align64(depth)-groups)*padded);
}

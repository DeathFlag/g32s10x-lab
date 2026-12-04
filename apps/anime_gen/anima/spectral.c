#include "spectral.h"
#include "anime_checkpoint.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { LOW=ANIMA_SPD_LOW, HIGH=ANIMA_SPD_HIGH, CHANNELS=ANIMA_SPD_CHANNELS,
       MODULATION_WORDS=28*3*6144+4096 };

typedef struct {
    float low[LOW * LOW], high[HIGH * HIGH];
    float tmp[HIGH * HIGH], freq[HIGH * HIGH];
} Spectral;

static void dct_basis(float *restrict basis, unsigned n)
{
    const double pi = acos(-1.0);
    for (unsigned k = 0; k < n; ++k) {
        double norm = sqrt((k ? 2.0 : 1.0) / n);
        for (unsigned j = 0; j < n; ++j)
            basis[k*n+j] = (float)(norm * cos(pi*k*(2*j+1)/(2*n)));
    }
}

/* Each transform reads and writes disjoint channel/workspace slices. This also
 * preserves the separate-buffer prototype's floating-point reduction order. */
static void forward(const float *restrict src, const float *restrict basis, unsigned n,
                    float *restrict tmp, float *restrict spectrum, unsigned stride)
{
    for (unsigned k = 0; k < n; ++k)
        for (unsigned j = 0; j < n; ++j) {
            float sum = 0;
            for (unsigned i = 0; i < n; ++i) sum += basis[k*n+i] * src[i*n+j];
            tmp[k*n+j] = sum;
        }
    for (unsigned k = 0; k < n; ++k)
        for (unsigned l = 0; l < n; ++l) {
            float sum = 0;
            for (unsigned j = 0; j < n; ++j) sum += tmp[k*n+j] * basis[l*n+j];
            spectrum[k*stride+l] = sum;
        }
}

static void inverse(const float *restrict spectrum, unsigned stride, const float *restrict basis,
                    unsigned n, float *restrict tmp, float *restrict dst, float amplitude)
{
    for (unsigned i = 0; i < n; ++i)
        for (unsigned l = 0; l < n; ++l) {
            float sum = 0;
            for (unsigned k = 0; k < n; ++k) sum += basis[k*n+i] * spectrum[k*stride+l];
            tmp[i*n+l] = sum;
        }
    for (unsigned i = 0; i < n; ++i)
        for (unsigned j = 0; j < n; ++j) {
            float sum = 0;
            for (unsigned l = 0; l < n; ++l) sum += tmp[i*n+l] * basis[l*n+j];
            dst[i*n+j] = amplitude * sum;
        }
}

static Spectral *workspace(unsigned low_side)
{
    Spectral *s=malloc(sizeof(*s));
    if(s){dct_basis(s->low,low_side);dct_basis(s->high,HIGH);}
    return s;
}

static float expansion_gain(void)
{
    const float ratio=(float)HIGH/LOW;
    return ratio/(1.f+(ratio-1.f)*.5f);
}

float anima_spectral_sigma(unsigned high_step)
{
    static const float base[]={.5f,.3f,0.f};
    return base[high_step]*expansion_gain();
}

static inline int reduce_grid(float *latent,unsigned low_side,unsigned channels)
{
    Spectral *s=workspace(low_side);
    if(!s)return -1;
    /* Consume each complete channel before writing its smaller prefix. */
    for(unsigned c=0;c<channels;c++){
        forward(latent+c*HIGH*HIGH,s->high,HIGH,s->tmp,s->freq,HIGH);
        inverse(s->freq,HIGH,s->low,low_side,s->tmp,latent+c*low_side*low_side,1.f);
    }
    free(s);
    return 0;
}

int anima_spectral_reduce(float *latent)
{
    return reduce_grid(latent,LOW,CHANNELS);
}

int anima_spectral_project(float *latent,unsigned side)
{
    /* Specialize each supported geometry, including the original 384 path. */
    switch(side) {
    case 32:return reduce_grid(latent,32,CHANNELS);
    case 40:return reduce_grid(latent,40,CHANNELS);
    case LOW:return anima_spectral_reduce(latent);
    default:return -1;
    }
}

/* Both grids use the same coefficients of the original 512 seed. The fine
 * output fits in the consumed prefix, as in reduce_grid. */
int anima_preview_seeds(float *full_seed,float *first_seed,unsigned first,unsigned final)
{
    if(!anima_preview_grids_supported(first,final))return -1;
    Spectral *s=workspace(final);
    float *first_basis=malloc(first*first*sizeof(float));
    if(!s || !first_basis){free(first_basis);free(s);return -1;}
    dct_basis(first_basis,first);
    for(unsigned c=0;c<CHANNELS;c++){
        forward(full_seed+c*HIGH*HIGH,s->high,HIGH,s->tmp,s->freq,HIGH);
        inverse(s->freq,HIGH,first_basis,first,s->tmp,first_seed+c*first*first,1.f);
        inverse(s->freq,HIGH,s->low,final,s->tmp,full_seed+c*final*final,1.f);
    }
    free(first_basis);free(s);return 0;
}

int anima_preview_lift(const float *first_clean,float *final_clean,unsigned first,unsigned final)
{
    if(!anima_preview_grids_supported(first,final))return -1;
    Spectral *s=malloc(sizeof(*s));
    if(!s)return -1;
    dct_basis(s->low,first);dct_basis(s->high,final);
    for(unsigned c=0;c<CHANNELS;c++){
        memset(s->freq,0,final*final*sizeof(float));
        forward(first_clean+c*first*first,s->low,first,s->tmp,s->freq,final);
        inverse(s->freq,final,s->high,final,s->tmp,final_clean+c*final*final,(float)final/first);
    }
    free(s);return 0;
}

int sote_spectral_noise(float *latent)
{
    return reduce_grid(latent,SOTE_LOW_SIDE,4);
}

int sote_spectral_lift(float *latent)
{
    const unsigned low=SOTE_LOW_SIDE;
    Spectral *s=workspace(low);
    if(!s)return -1;
    for(unsigned c=4;c-- > 0;){
        memset(s->freq,0,sizeof(s->freq));
        forward(latent+c*low*low,s->low,low,s->tmp,s->freq,HIGH);
        inverse(s->freq,HIGH,s->high,HIGH,s->tmp,latent+c*HIGH*HIGH,(float)HIGH/low);
    }
    free(s);
    return 0;
}

int anima_spectral_expand(float *latent,const float *noise)
{
    Spectral *s=workspace(LOW);
    if(!s)return -1;
    float gain=expansion_gain();
    /* Expand from the end so the larger output never overwrites unread low channels. */
    for(unsigned c=CHANNELS;c-- > 0;){
        for(unsigned j=0;j<HIGH*HIGH;j++)s->freq[j]=.5f*noise[c*HIGH*HIGH+j];
        forward(latent+c*LOW*LOW,s->low,LOW,s->tmp,s->freq,HIGH);
        inverse(s->freq,HIGH,s->high,HIGH,s->tmp,latent+c*HIGH*HIGH,gain);
    }
    free(s);
    return 0;
}

static int table_digest(AnimeModel *model,const AnimeWeight *w,uint8_t *buf,uint32_t *digest)
{
    if(!w || w->type!=ANIME_F32 || w->ndim!=1 || w->dim[0]!=MODULATION_WORDS)return -1;
    uint32_t hash=2166136261U;
    for(unsigned off=0;off<w->bytes;){
        unsigned n=w->bytes-off;
        if(n>8192)n=8192;
        if(anime_read(model,w->offset+off,buf,n))return -1;
        hash=anime_ck_checksum(hash,buf,n);
        off+=n;
    }
    *digest=hash;
    return 0;
}

int anima_spectral_open(AnimeModel *tables,const char *directory,uint32_t *identity)
{
    char path[192];
    AnimeModel pre={.fd=-1};
    uint8_t *buf=malloc(8192);
    uint32_t hash;
    int rc=-1;
    snprintf(path,sizeof(path),"%s/spd.anq",directory);
    if(!buf || anime_model_open(tables,path) || tables->count!=2)goto done;
    snprintf(path,sizeof(path),"%s/pre.anq",directory);
    if(anime_model_open(&pre,path) || pre.size!=tables->source_size ||
       table_digest(&pre,anime_weight(&pre,"schedule.0250"),buf,&hash) || hash!=tables->source_stamp)goto done;
    uint32_t key=hash;
    static const char *const names[]={"schedule.0308","schedule.0148"};
    for(unsigned i=0;i<2;i++){
        const AnimeWeight *w=anime_weight(tables,names[i]);
        uint32_t sigma_bits;
        float sigma=anima_spectral_sigma(i);
        memcpy(&sigma_bits,&sigma,sizeof(sigma_bits));
        if(table_digest(tables,w,buf,&hash) || w->reserved[0]!=hash || w->reserved[1]!=sigma_bits)goto done;
        key=anime_ck_checksum(key,&hash,sizeof(hash));
    }
    tables->bytes_read+=pre.bytes_read;
    *identity=key;
    rc=0;
done:
    free(buf);
    anime_model_close(&pre);
    if(rc)anime_model_close(tables);
    return rc;
}

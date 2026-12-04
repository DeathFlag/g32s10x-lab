#include "life_aie.h"

#include <string.h>

#if defined(__riscv_xingenicaie)
#include <riscv_aie.h>
typedef aie_vfloat32_t lane_t;
static inline lane_t add(lane_t a,lane_t b){return _aie_faddw(a,b);}
static inline lane_t sub(lane_t a,lane_t b){return _aie_fsubw(a,b);}
static inline lane_t mul(lane_t a,lane_t b){return _aie_fmulw(a,b);}
const char *life_vector_name(void){return "aie";}
#else
typedef float lane_t __attribute__((vector_size(16)));
static inline lane_t add(lane_t a,lane_t b){return a+b;}
static inline lane_t sub(lane_t a,lane_t b){return a-b;}
static inline lane_t mul(lane_t a,lane_t b){return a*b;}
const char *life_vector_name(void){return "portable-vector";}
#endif

enum { HALO=4, STRIDE=LIFE_MAX_GRID+2*HALO };
static float row_cache[2][3][STRIDE] __attribute__((aligned(64)));

static inline lane_t splat(float x){return (lane_t){x,x,x,x};}

static inline lane_t load(const float *address)
{
    lane_t out;
    __builtin_memcpy(&out,address,sizeof(out));
    return out;
}

static void cache_row(float *dest,const float *source,unsigned n)
{
    memcpy(dest+HALO,source,n*sizeof(*source));
    dest[HALO-1U]=source[n-1U];
    dest[HALO+n]=source[0];
}

static inline lane_t laplace(const float *center,const float *up,const float *down,lane_t state)
{
    lane_t edge=add(add(add(load(center-1),load(center+1)),load(up)),load(down));
    lane_t corner=add(add(add(load(up-1),load(up+1)),load(down-1)),load(down+1));
    return sub(add(mul(splat(0.20f),edge),mul(splat(0.05f),corner)),state);
}

void life_gray_scott_vector(life_sim_t *sim,const life_preset_t *p)
{
    const unsigned n=sim->grid;
    const float *const channels[2]={sim->a,sim->b};
    const lane_t da=splat(p->diffuse_a),db=splat(p->diffuse_b);
    const lane_t feed=splat(p->feed),killfeed=splat(p->kill+p->feed),dt=splat(p->dt);
    unsigned up=0, center=1, down=2;
    for(unsigned c=0;c<2;c++){
        cache_row(row_cache[c][up],channels[c]+(n-1U)*n,n);
        cache_row(row_cache[c][center],channels[c],n);
    }
    for(unsigned y=0;y<n;y++){
        unsigned next=((y+1U)&(n-1U))*n;
        cache_row(row_cache[0][down],sim->a+next,n);
        cache_row(row_cache[1][down],sim->b+next,n);
        for(unsigned x=0;x<n;x+=4){
            unsigned column=x+HALO;
            const float *pa=row_cache[0][center]+column,*pb=row_cache[1][center]+column;
            lane_t a=load(pa),b=load(pb);
            lane_t la=laplace(pa,row_cache[0][up]+column,row_cache[0][down]+column,a);
            lane_t lb=laplace(pb,row_cache[1][up]+column,row_cache[1][down]+column,b);
            lane_t reaction=mul(mul(a,b),b);
            lane_t next_a=add(a,mul(add(sub(mul(da,la),reaction),mul(feed,sub(splat(1),a))),dt));
            lane_t next_b=add(b,mul(sub(add(mul(db,lb),reaction),mul(killfeed,b)),dt));
            __builtin_memcpy(sim->na+y*n+x,&next_a,sizeof(next_a));
            __builtin_memcpy(sim->nb+y*n+x,&next_b,sizeof(next_b));
        }
        unsigned reusable=up;
        up=center;center=down;down=reusable;
    }
}

void life_lenia_vector_row(const float *data,unsigned n,unsigned y,unsigned radius,
                           const float *kernel,float *row)
{
    unsigned mask=n-1U;
    int r=(int)radius;
    for(unsigned x=0;x<n;x+=4U){
        lane_t total=splat(0.0f);
        const float *weight=kernel;
        int interior=x>=radius && x+3U+radius<n;
        for(int dy=-r;dy<=r;dy++){
            const float *source=data+((y+dy)&mask)*n;
            for(int dx=-r;dx<=r;dx++){
                unsigned first=x+dx;
                lane_t cells;
                if(interior){
                    cells=load(source+first);
                }else{
                    cells=(lane_t){source[first&mask],source[(first+1U)&mask],
                                   source[(first+2U)&mask],source[(first+3U)&mask]};
                }
                total=add(total,mul(cells,splat(*weight++)));
            }
        }
        __builtin_memcpy(row+x,&total,sizeof(total));
    }
}

void life_quantize_row(const float *source,uint8_t *dest,unsigned count)
{
    unsigned x=0;
#if defined(__riscv_xingenicaie)
    const lane_t zero=splat(0.0f),limit=splat(95.0f),scale=splat(160.0f);
    for(;x+4U<=count;x+=4U){
        const lane_t value=_aie_fminw(_aie_fmaxw(mul(load(source+x),scale),zero),limit);
        const aie_vuint32_t levels=_aie_ftruncuw(value);
        dest[x]=(uint8_t)levels[0];
        dest[x+1U]=(uint8_t)levels[1];
        dest[x+2U]=(uint8_t)levels[2];
        dest[x+3U]=(uint8_t)levels[3];
    }
#endif
    for(;x<count;x++){
        const float value=source[x]*160.0f;
        dest[x]=value>=95.0f?95U:value>0.0f?(uint8_t)value:0U;
    }
}

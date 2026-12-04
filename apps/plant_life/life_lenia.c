#include "life_lenia.h"
#include "life_aie.h"

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

enum { RADIUS_MAX = 13, KERNEL_STRIDE = RADIUS_MAX * 2 + 1 };
static const float pi=3.14159265358979323846f;
static float kernel[KERNEL_STRIDE*KERNEL_STRIDE];
static unsigned kernel_radius;
static float twiddle_cos[LIFE_MAX_GRID], twiddle_sin[LIFE_MAX_GRID];
static unsigned twiddle_ready;
static uint32_t (*timer)(void);
static life_lenia_timings_t *profile;

void life_lenia_timing(uint32_t (*clock)(void),life_lenia_timings_t *timing)
{
    timer=clock;
    profile=timing;
}

enum phase {
    IDLE, KERNEL_ROWS, KERNEL_COLS, KERNEL_COPY,
    INPUT_ROWS, INPUT_COLS, PRODUCT, OUTPUT_ROWS, OUTPUT_COLS, GROWTH
};
static struct {
    float *real, *imag, *spectrum;
    uint16_t grid, prepared_grid;
    uint8_t radius, prepared_radius;
    enum phase current;
    unsigned row;
    float moisture, light;
} fft;

static void ensure_kernel(unsigned radius)
{
    if (kernel_radius==radius) return;
    const int r=(int)radius;
    float sum=0.0f;
    unsigned at=0;
    for (int y=-r; y<=r; y++) {
        for (int x=-r; x<=r; x++) {
            float d=sqrtf((float)(x*x+y*y))/(float)r;
            float weight=0.0f;
            if (d>0.0f && d<1.0f)
                weight=expf(4.0f-1.0f/(d*(1.0f-d)));
            sum+=weight;
            kernel[at++]=weight;
        }
    }
    for (unsigned i=0; i<at; i++) kernel[i]/=sum;
    kernel_radius=radius;
}

const float *life_lenia_weights(unsigned radius)
{
    if(radius<2U || radius>RADIUS_MAX)return NULL;
    ensure_kernel(radius);
    return kernel;
}

static float grow(float old, float potential, const lenia_preset_t *rule, float moisture, float light)
{
    float mean=rule->mu+0.004f*light;
    float diff=(potential-mean)/rule->sigma;
    float rate=2.0f*expf(-0.5f*diff*diff)-1.0f;
    float next=old+rule->dt*(1.0f+0.07f*moisture)*rate;
    return next<0.0f?0.0f:next>1.0f?1.0f:next;
}

void life_lenia_reference(life_sim_t *sim, float moisture, float light)
{
    const lenia_preset_t *rule=life_lenia_preset(sim->preset);
    const unsigned n=sim->grid, mask=n-1U;
    const int r=rule->kernel_radius;
    ensure_kernel((unsigned)r);
    for (unsigned y=0; y<n; y++) {
        float potentials[LIFE_MAX_GRID];
        uint32_t start=timer?timer():0;
        if(sim->backend==LIFE_BACKEND_VECTOR){
            life_lenia_vector_row(sim->a,n,y,(unsigned)r,kernel,potentials);
        }else{
            for (unsigned x=0; x<n; x++) {
                float potential=0.0f;
                const float *weight=kernel;
                for (int dy=-r; dy<=r; dy++) {
                    const float *source=sim->a+(size_t)((y+dy)&mask)*n;
                    for (int dx=-r; dx<=r; dx++) potential+=source[(x+dx)&mask]*(*weight++);
                }
                potentials[x]=potential;
            }
        }
        uint32_t growth=timer?timer():0;
        if(profile)profile->conv_us+=growth-start;
        for(unsigned x=0;x<n;x++){
            unsigned i=y*n+x;
            sim->na[i]=grow(sim->a[i],potentials[x],rule,moisture,light);
            sim->nb[i]=0.0f;
        }
        if(profile)profile->growth_us+=timer()-growth;
    }
}

static void make_twiddles(void)
{
    if (twiddle_ready) return;
    for (unsigned half=1; half<LIFE_MAX_GRID; half*=2U) {
        for (unsigned j=0; j<half; j++) {
            float angle=pi*(float)j/(float)half;
            twiddle_cos[half+j]=cosf(angle);
            twiddle_sin[half+j]=sinf(angle);
        }
    }
    twiddle_ready=1;
}

static void transform(float *real, float *imag, unsigned n, int inverse)
{
    unsigned j=0;
    for (unsigned i=1; i<n; i++) {
        unsigned bit=n>>1;
        while (j&bit){j^=bit;bit>>=1;}
        j^=bit;
        if (i<j) {
            float value=real[i]; real[i]=real[j]; real[j]=value;
            value=imag[i]; imag[i]=imag[j]; imag[j]=value;
        }
    }
    float sign=inverse?1.0f:-1.0f;
    for (unsigned half=1; half<n; half*=2U) {
        for (unsigned start=0; start<n; start+=2U*half) {
            for (unsigned k=0; k<half; k++) {
                unsigned a=start+k, b=a+half;
                float co=twiddle_cos[half+k], si=twiddle_sin[half+k]*sign;
                float rx=co*real[b]-si*imag[b], ix=si*real[b]+co*imag[b];
                float ar=real[a], ai=imag[a];
                real[b]=ar-rx; imag[b]=ai-ix;
                real[a]=ar+rx; imag[a]=ai+ix;
            }
        }
    }
}

static void transform_column(unsigned column, unsigned n, int inverse)
{
    float real[LIFE_MAX_GRID], imag[LIFE_MAX_GRID];
    for (unsigned y=0; y<n; y++) {
        real[y]=fft.real[y*n+column];
        imag[y]=fft.imag[y*n+column];
    }
    transform(real,imag,n,inverse);
    for (unsigned y=0; y<n; y++) {
        fft.real[y*n+column]=real[y];
        fft.imag[y*n+column]=imag[y];
    }
}

static int prepare(life_sim_t *sim, float moisture, float light)
{
    if (!fft.real) {
        float *memory=malloc(3U*LIFE_MAX_CELLS*sizeof(float));
        if (!memory) return 0;
        fft.real=memory;
        fft.imag=memory+LIFE_MAX_CELLS;
        fft.spectrum=memory+2U*LIFE_MAX_CELLS;
    }
    make_twiddles();
    fft.grid=sim->grid;
    fft.radius=life_lenia_preset(sim->preset)->kernel_radius;
    fft.moisture=moisture;
    fft.light=light;
    fft.row=0;
    if (fft.prepared_grid==fft.grid && fft.prepared_radius==fft.radius) {
        fft.current=INPUT_ROWS;
        return 1;
    }
    ensure_kernel(fft.radius);
    const unsigned n=fft.grid, mask=n-1U;
    memset(fft.real,0,n*n*sizeof(float));
    memset(fft.imag,0,n*n*sizeof(float));
    int r=fft.radius;
    unsigned at=0;
    for (int y=-r; y<=r; y++)
        for (int x=-r; x<=r; x++)
            fft.real[((unsigned)y&mask)*n+((unsigned)x&mask)]=kernel[at++];
    fft.current=KERNEL_ROWS;
    return 1;
}

int life_lenia_fft_slice(life_sim_t *sim, unsigned rows, float moisture, float light)
{
    if (fft.current==IDLE && !prepare(sim,moisture,light)) return -1;
    const unsigned n=fft.grid;
    for (unsigned work=0; work<rows; work++) {
        unsigned row=fft.row;
        float *real=fft.real+row*n, *imag=fft.imag+row*n;
        enum phase phase=fft.current;
        uint32_t start=timer?timer():0;
        switch (phase) {
        case KERNEL_ROWS: transform(real,imag,n,0); break;
        case KERNEL_COLS: transform_column(row,n,0); break;
        case KERNEL_COPY: memcpy(fft.spectrum+row*n,real,n*sizeof(*real)); break;
        case INPUT_ROWS:
            memcpy(real,sim->a+row*n,n*sizeof(*real));
            memset(imag,0,n*sizeof(*imag));
            if(profile){uint32_t packed=timer();profile->pack_us+=packed-start;start=packed;}
            transform(real,imag,n,0);
            break;
        case INPUT_COLS: transform_column(row,n,0); break;
        case PRODUCT:
            for (unsigned x=0; x<n; x++) {
                float weight=fft.spectrum[row*n+x];
                real[x]*=weight;
                imag[x]*=weight;
            }
            break;
        case OUTPUT_ROWS: transform(real,imag,n,1); break;
        case OUTPUT_COLS: transform_column(row,n,1); break;
        case GROWTH:{
            float scale=1.0f/(float)(n*n);
            const lenia_preset_t *rule=life_lenia_preset(sim->preset);
            for (unsigned x=0; x<n; x++) {
                unsigned i=row*n+x;
                sim->na[i]=grow(sim->a[i],real[x]*scale,rule,fft.moisture,fft.light);
                sim->nb[i]=0.0f;
            }
            break;
        }
        default: return -1;
        }
        if(profile){
            uint32_t elapsed=timer()-start;
            if(phase==GROWTH)profile->growth_us+=elapsed;
            else profile->conv_us+=elapsed;
        }
        if (++fft.row==n) {
            fft.row=0;
            if (fft.current==GROWTH) {
                fft.current=IDLE;
                return 1;
            }
            if (fft.current==KERNEL_COPY) {
                fft.prepared_grid=fft.grid;
                fft.prepared_radius=fft.radius;
            }
            fft.current=(enum phase)(fft.current+1);
        }
    }
    return 0;
}

void life_lenia_abort(void) { fft.current=IDLE; }

void life_lenia_release(void)
{
    free(fft.real);
    memset(&fft,0,sizeof(fft));
}

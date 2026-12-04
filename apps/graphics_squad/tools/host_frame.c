#include "squad_render.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static uint16_t pixels[SQUAD_WIDTH*SQUAD_HEIGHT];

uint32_t squad_now_us(void)
{
    struct timespec t;
    timespec_get(&t,TIME_UTC);
    return (uint32_t)((uint64_t)t.tv_sec*1000000U+t.tv_nsec/1000U);
}

int main(int argc,char **argv)
{
    if (argc!=3) return 2;
    const unsigned tick=(unsigned)strtoul(argv[1],0,10);
    squad_sim_t sim;
    squad_sim_init(&sim);
    for (unsigned i=0;i<tick;++i) squad_sim_step(&sim);
    squad_render_stats_t stats;
    if (squad_render(pixels,SQUAD_WIDTH,&sim,&stats,0,0,false)) return 3;
    FILE *out=fopen(argv[2],"wb");
    if (!out) return 4;
    fprintf(out,"P6\n%u %u\n255\n",SQUAD_WIDTH,SQUAD_HEIGHT);
    for (unsigned i=0;i<SQUAD_WIDTH*SQUAD_HEIGHT;++i) {
        const uint16_t c=pixels[i];
        const unsigned char rgb[]={ (c>>11)*255U/31U, ((c>>5)&63U)*255U/63U, (c&31U)*255U/31U };
        fwrite(rgb,sizeof(rgb),1,out);
    }
    fclose(out);
    fprintf(stderr,"tick=%u phase=%u wave=%u camera=%.2f stage=%u/%u/%u/%u/%u tri=%u pix=%u\n",
        tick,sim.phase,sim.wave,(double)sim.camera.chase,stats.background_us,stats.arena_us,
        stats.actors_us,stats.effects_us,stats.hud_us,stats.raster.rasterized_triangles,
        stats.raster.depth_passed_pixels);
    return 0;
}
/* Test the actual store against two anonymous files. No medium or mount. */
#include <assert.h>
#include <math.h>
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "mountain_rays.h"

static FILE *slots[2];
static jmp_buf idle;
static void (*task)(void *);
static FILE *fake_open(const char *path, const char *mode)
{
    int n = strstr(path,"world1.sav") != NULL;
    assert(strstr(path,n ? "world1.sav" : "world0.sav"));
    if (mode[0] == 'w') assert(ftruncate(fileno(slots[n]),0) == 0);
    rewind(slots[n]);
    return slots[n];
}
static int fake_stat(const char *path,struct stat *s)
{
    assert(!strncmp(path,"/mscblk1p0",10));
    s->st_mode=S_IFDIR;
    return 0;
}
#define stat(path,s) fake_stat(path,s)
#define mkdir(path,mode) (-1)
#define fopen fake_open
#define fclose(f) fflush(f)
#define IM_OK 0
#define board_msc_register_devices() 0
#define im_msc_device_start(x) 0
#define im_shell_printf printf
#define os_msleep(ms) longjmp(idle,1)
#define os_thread_create(name,n,entry,arg) (task=(entry))
#include "mountain_store.c"
#undef fclose
static void write_slot(mountain_sim_t *s)
{
    assert(mountain_store_request(s));
    assert(!mountain_store_request(s));
    if (!setjmp(idle)) task(NULL);
    assert(!busy && !store_error);
}
static mountain_sim_t scene, recovered;
int main(void)
{
    slots[0]=tmpfile(); slots[1]=tmpfile();
    assert(slots[0] && slots[1]);
    mountain_sim_init(&scene,0x20261127);
    assert(!mountain_store_start(&scene) && mounted);
    for (int n=0;n<220;n++) mountain_sim_step(&scene);
    scene.mode=MTN_MODE_LIVE;
    scene.sound_muted=true;
    write_slot(&scene);
    unsigned first=scene.frame;
    const uint8_t low[]={22,36,51},high[]={135,174,210};
    uint32_t h=2166136261u;
    unsigned valid=0;
    for (int n=0;n<180;n++) {
        mountain_sim_cycle_zoom(&scene);
        mountain_sim_orbit(&scene,n%2?.75f:-.78f,n%2?.15f:-.13f);
        mountain_sim_step(&scene);
        mountain_rays_begin(&scene,(mtn_vec3_t){.3f,.85f,.3f},
          (mtn_vec3_t){n%2?6.0f:-2.0f,2.0f,3.0f},low,high,230);
        const mtn_surface_light_t *lights=mountain_rays_collect();
        if (!lights) continue;
        valid++;
        for(unsigned j=0;j<RT_CELLS;j++) {
            h=(h^lights[j].reflection)*16777619u;
            h=(h^lights[j].direct)*16777619u;
            h=(h^lights[j].ambient)*16777619u;
            h=(h^lights[j].green)*16777619u;
        }
    }
    const mtn_ray_stats_t *r=mountain_rays_stats();
    assert(valid && r->applied && r->rays && r->filtered_cells && !r->failures);
    write_slot(&scene);
    assert(mountain_store_start(&recovered) && serial_number==2);
    assert(recovered.frame==scene.frame && recovered.sound_muted && recovered.seed==scene.seed);
    assert(!memcmp(&recovered.cam,&scene.cam,sizeof(scene.cam)));
    assert(!ftruncate(fileno(slots[0]),9));
    assert(mountain_store_start(&recovered) && serial_number==1 && recovered.frame==first);
    assert(!fseek(slots[1],16,SEEK_SET));
    assert(fputc(0,slots[1])!=EOF && !fflush(slots[1]));
    assert(!mountain_store_start(&recovered));
    fclose(slots[0]); fclose(slots[1]);
    printf("mountain store two slots, busy, truncated and corrupt OK. camera=180 valid=%u tiles=%u rays=%u filtered=%u hash=%08x\n",
           valid,r->applied,r->rays,r->filtered_cells,h);
}

"""Linux host-only composition benchmark; NEVER a board FPS measurement.

Compare current cached home and cached/uncached settings composition.
The historical v2.3 source-rewrite benchmark is retired. The cached case
rebuilds every fifth 40 ms UI frame (5 Hz). Temporary
sources/binaries are removed automatically. No USB/display access.
"""
from pathlib import Path
import statistics
import subprocess
import tempfile

HARNESS = r'''
#define _POSIX_C_SOURCE 200809L
#include "hub_ui.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
static double seconds(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec+t.tv_nsec/1e9;}
int main(void){
    hub_ui_t s;hub_ui_init(&s,480,854);s.video_valid=s.host_alive=s.clock_valid=true;
    s.rotation=1;s.clock_seconds=45296;s.clock_at_ms=0;
    s.settings=MODAL;s.settings_from=s.settings_to=MODAL?256:0;s.volume_valid=true;
    uint16_t *out=malloc(480*854*2),*cache=malloc(480*854*2),*small=malloc(HUB_BACK_W*HUB_BACK_H*2);
    hub_settings_cache_t modal={.pixels=malloc(HUB_SETTINGS_PIXELS*2),.capacity=HUB_SETTINGS_PIXELS};
    assert(out&&cache&&small&&modal.pixels);unsigned checksum=0;
    for(int sample=0;sample<5;sample++){
        modal.valid=false;
        double begin=seconds();
        for(int frame=0;frame<50;frame++){
            if(!CACHED||frame%5==0){
                for(int y=0;y<HUB_BACK_H;y++)for(int x=0;x<HUB_BACK_W;x++)
                    small[y*HUB_BACK_W+x]=(uint16_t)((x*7+y*31+frame*97)&65535);
            }
            if(CACHED){
                if(frame%5==0)assert(hub_ui_prepare_glass(&s,small,cache));
                s.volume=(unsigned)frame*2;
                if(SETTINGS_CACHE)hub_ui_render_materials(&s,out,4000+frame*40,cache,&modal);
                else hub_ui_render_cached(&s,out,4000+frame*40,cache);
            }else{
                for(int y=0;y<854;y++)for(int x=0;x<480;x++)out[y*480+x]=small[(y/4)*HUB_BACK_W+x/4];
                hub_ui_render_over(&s,out,4000+frame*40);
            }
            checksum+=out[frame*37];
        }
        printf("%.3f\n",(seconds()-begin)*1e6/50);
    }
    fprintf(stderr,"checksum=%u\n",checksum);free(out);free(cache);free(small);free(modal.pixels);return 0;
}
'''

def run(src):
    import sys
    sys.path.insert(0,str(src/'ui'))
    from theme_manifest import load_theme,sources,write_config
    theme=load_theme(src,'endfield')
    with tempfile.TemporaryDirectory(prefix='g32_glass_bench_') as directory:
        temp=Path(directory);(temp/'main.c').write_text(HARNESS);results={}
        write_config(src,theme,temp/'hub_theme_config.h')
        for name,modal,settings_cache in [('home_cached_5hz',0,0),('settings_per_frame',1,0),('settings_cached_5hz',1,1)]:
            exe=temp/name
            command=['gcc','-std=c11','-O2','-I'+str(src),'-I'+str(temp),'-I'+str(src/'ui/themes/endfield'),
                     '-DCACHED=1','-DMODAL='+str(modal),'-DSETTINGS_CACHE='+str(settings_cache),str(temp/'main.c')]
            subprocess.run(command+[str(p) for p in sources(src,theme)]+['-o',str(exe)],check=True)
            result=subprocess.run([str(exe)],capture_output=True,text=True,check=True,timeout=30)
            results[name]=statistics.median(float(v) for v in result.stdout.splitlines())
    print('HOST ONLY composition median us/frame (not board FPS or latency):',results)
    print('HOST ONLY settings cached/per-frame ratio: %.3f' % (results['settings_cached_5hz']/results['settings_per_frame']))

if __name__=='__main__':
    import sys
    run(Path(sys.argv[1]) if len(sys.argv)>1 else Path(__file__).resolve().parent.parent)

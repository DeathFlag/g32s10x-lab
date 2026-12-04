#include "anime_board.h"
#include "anime_fat_extent.h"
#include "anime_generate.h"
#include "anime_math.h"
#include "anime_panel.h"
#include "anime_preview.h"
#include "anime_style.h"
#include "anime_text_prepared.h"
#include "anime_upscale.h"
#include "anima/generate.h"
#include "anima/prompt_cache.h"
#include "anima/mixed_cache.h"
#include "anima/probe.h"
#include "anima/spectral.h"
#include "board_pins.h"
#include "board_touch.h"
#include "chat_kb.h"
#include "chat_tf.h"
#include "im_error.h"
#include "im_input.h"
#include "im_log.h"
#include "im_shell.h"
#include "im_time.h"
#include "im_touch.h"
#include "lcd_tft050_v30a05t.h"
#include "lv_port_disp.h"
#include "lv_port_panel.h"
#include "lvgl.h"
#include "src/misc/cache/instance/lv_image_cache.h"
#include "newlib_port.h"
#include "os/os.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

LV_FONT_DECLARE(lv_font_chat_sc_16);
int anime_tnpu_dot(const int8_t *,const int8_t *,int32_t *,unsigned,unsigned,unsigned);
unsigned anime_tnpu_jobs(void);
void anime_tnpu_disable(void);
int an_short_bench(void);
unsigned an_short_control(int);
unsigned an_short_jobs(void);
void anima_probe_scratch(unsigned);
static int owner,ready;
static DEFINE_MUTEX(lock);
static int queued,completed;
static unsigned next_id=1,latest_id,chosen_steps=4;
static int assets_ready,anima_ready,tiny_ready,taew_ready,spd_ready;
static unsigned chosen_model,chosen_size=512;
typedef enum { GRID_NATIVE, GRID_PROGRESSIVE, GRID_PROJECTED, GRID_SHORT_MIXED, GRID_SOTE_MIXED, GRID_UPSCALE,
               GRID_COARSE_FIRST, GRID_FIRST_224, GRID_FIRST_192 } SamplingGrid;
enum { JOB_UPSCALE_FILE=13, JOB_TEXT_PANELS=14, JOB_TEXT_PACK=15, JOB_SHORT_BENCH, JOB_SHORT_OFF, JOB_SHORT_ON, JOB_KV_PRIME, JOB_KV_SMALL, JOB_KV_LARGE };
/* The full conditioning matched in both orders on G32S107. An explicit
 * text-panel benchmark can update this choice for the currently attached card. */
static int shared_text_ready=1;
static SamplingGrid chosen_grid;
static int chosen_tiny,chosen_short_taew;
static unsigned chosen_style=ANIMA_STYLE_COOL;
static int model_selected_by_user;
static AnimaPromptCache previous_prompt;
static AnimeTextCache prepared_text;
static AnimaMixedCache previous_mixed;
static uint32_t chosen_seed=20261120;
static char phase[184]="等待模型安装";
enum { DRAW_NO_DEPTH=1, DRAW_NO_MLP=2, DRAW_NO_HALF=4, DRAW_NO_INPUT=8, DRAW_BUFFER_STATE=16, DRAW_STAGE_ATTENTION=32, DRAW_NO_MIXED_CACHE=64, DRAW_TEXT_PANELS=128, DRAW_ASYNC_WEIGHTS=256,
       DRAW_GROUP_WEIGHTS=512,DRAW_EXTENT_READS=1024,DRAW_RAW_TEXT=2048,DRAW_SCALAR_OUTPUT=4096,DRAW_STOCK_SPATIAL=8192,
       DRAW_NO_RESIDENT=16384 };
static struct {char prompt[512];unsigned model,style,size,steps,id,source_id;uint32_t seed;int tiny,fast_six,fresh_sampling,cold_text,disabled_kernels,whole_maps;SamplingGrid grid;AnimaDecoder decoder;AnimaTextPrecision text_precision;} request;
static lv_obj_t *textarea,*keyboard,*status_text,*view,*steps_label,*seed_label,*model_label,*size_label,*style_label;
static im_input_handle_t *touch;
static lv_image_dsc_t preview;
static uint16_t *preview_pixels;
enum { SCENE_PLATFORM, SCENE_STREET, SCENE_COURIER, SCENE_AMBER, SCENE_PORTRAIT };
static const char *const demo[]={
    "雨夜，穿着黄色雨衣和红色雨靴的黑色短发少女站在电车站，全身，铁轨，地面倒影，广角，细节丰富",
    "黄昏，安静的商店街，没有人物，木质店铺，电线杆，晚霞，广角，温暖的光线",
    "学园信使手持乘车卡，回头看向镜头。风吹起蓝黑短发和敞开的黄雨衣，露出带银色搭扣的深蓝制服。膝上取景，人物占画面三分之二。湿发掠过蓝眼睛，嘴角微扬，背后亮着列车灯，低角度，画面铺满。",
    "短发少女撑着黄伞，穿黄雨衣、黑色连裤袜和黄雨靴，全身站在空旷的有顶站台。右侧窗户透进暖光，湿地映出金色倒影，远处站台消失在薄雾中，平视，对称构图。",
    "黑色短碎发的年轻女子，半身，眼睛细长，脸部轮廓利落，平静地看向一侧。一只手插在黄色雨衣口袋里，头顶是黄伞。脸颊的阴影柔和，身后远处的站台灯光模糊。"
};
static const char *const reference_prompt[]={
    "anime illustration, full body, one girl with short black hair wearing a yellow raincoat and red boots, standing under the canopy of a railway station on a rainy night, train tracks, reflections on wet pavement, wide shot, detailed background",
    "anime background art, scenery, no humans, a quiet Japanese shopping street at sunset, orange clouds, old wooden storefronts, power lines, perspective, warm light, detailed background",
    "A confident academy courier looks back at the viewer, holding a transit pass. Wind lifts her short blue-black hair and open yellow raincoat over a navy uniform with silver buckles. Framed from the knees up, she fills two thirds of the image. Fine wet strands across her blue eyes, soft skin shading, a wry smile, a glowing train behind her, low angle, full-bleed artwork.",
    "A full-length girl with short black hair in a mustard-yellow raincoat, black tights and yellow rain boots holds an ochre umbrella on an empty covered station platform. Warm light enters through the windows on the right. Soft golden reflections on wet concrete, the distant platform fading into haze, quiet symmetrical eye-level composition.",
    "Waist-up woman with tousled short black hair, narrow gray eyes, sharp chin and a calm sideways gaze. One hand in her yellow raincoat pocket, an ochre umbrella overhead, softly shaded cheeks, amber station lights blurred behind her."
};
int anime_claim(void){int zero=0;return __atomic_compare_exchange_n(&owner,&zero,1,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);}
static size_t dit_budget(unsigned size)
{
    newlib_heap_info_t heap;
    return size==512 && newlib_heap_get_info(&heap)?anima_dit_budget_for_heap(size,heap.free_bytes):0;
}
void anime_release(void){__atomic_store_n(&owner,0,__ATOMIC_RELEASE);}

static void set_phase(void *user,const char *s)
{
    (void)user;
    os_mutex_lock(&lock);snprintf(phase,sizeof(phase),"%s",s);os_mutex_unlock(&lock);
    IM_LOGI("ANIME phase %s",s);
}
void anime_refresh_assets(void)
{
    const char *const files[]={ANIME_DIR "/unet.anq",ANIME_DIR "/clip.anq",
        ANIME_DIR "/vae.anq",ANIME_DIR "/clip.bpe",ANIME_DIR "/zh.dict"};
    struct stat st;
    int present=1;
    for(unsigned i=0;i<sizeof(files)/sizeof(files[0]);i++)
        if(stat(files[i],&st) || st.st_size<=0){present=0;break;}
    __atomic_store_n(&assets_ready,present,__ATOMIC_RELEASE);
    __atomic_store_n(&tiny_ready,stat(ANIME_DIR "/taesd.anq",&st)==0 && st.st_size>0,__ATOMIC_RELEASE);
    const char *const other[]={"tokens.bin","qwen.anq","adapter.anq","pre.anq",
        "dit0.anq","dit1.anq","dit2.anq","dit3.anq","vae.anq","zh.dict"};
    int available=1;
    for(unsigned i=0;i<sizeof(other)/sizeof(other[0]);i++) {
        char path[96];snprintf(path,sizeof(path),ANIMA_DIR "/%s",other[i]);
        if(stat(path,&st) || st.st_size<=0){available=0;break;}
    }
    __atomic_store_n(&anima_ready,available,__ATOMIC_RELEASE);
    __atomic_store_n(&taew_ready,stat(ANIMA_DIR "/taew.anq",&st)==0 && st.st_size>0,__ATOMIC_RELEASE);
    __atomic_store_n(&spd_ready,stat(ANIMA_DIR "/spd.anq",&st)==0 && st.st_size>0,__ATOMIC_RELEASE);
    set_phase(NULL,present || available?"就绪":"请通过 USB 安装模型");
}
static void picture_path(char *p,unsigned n,unsigned id){snprintf(p,n,ANIME_DIR "/art%06u.bmp",id);}
static void publish_picture(unsigned id)
{
    os_mutex_lock(&lock);latest_id=id;next_id=id+1;completed++;os_mutex_unlock(&lock);
}
static unsigned first_pixels(SamplingGrid grid)
{
    switch(grid){
    case GRID_COARSE_FIRST:return 256;
    case GRID_FIRST_224:return 224;
    case GRID_FIRST_192:return 192;
    default:return 0;
    }
}
static int projected_grid(SamplingGrid grid){return grid==GRID_PROJECTED || grid==GRID_UPSCALE || first_pixels(grid);}
static AnimaMixedSchedule mixed_mode(SamplingGrid grid)
{
    if(grid==GRID_PROGRESSIVE)return ANIMA_MIXED_EIGHT;
    if(grid==GRID_SHORT_MIXED)return ANIMA_MIXED_SHORT;
    return ANIMA_MIXED_OFF;
}
static int launch(unsigned model,unsigned style,const char *text,unsigned size,unsigned steps,
                  uint32_t seed,int tiny,int fast_six,SamplingGrid grid,int fresh_sampling,int cold_text,int disabled_kernels,AnimaDecoder decoder,AnimaTextPrecision precision)
{
    AnimaMixedSchedule mixed=mixed_mode(grid);
    if(!ready || !text || !text[0] || strlen(text)>=sizeof(request.prompt) ||
       (size!=128 && size!=256 && size!=512 && !(model && (size==320 || size==384 || size==448 || size==768 || size==1024))) ||
       !steps || steps>(model?12U:8U) || style>=ANIMA_STYLE_COUNT || (fast_six && (!model || steps!=6)) ||
       (mixed && (!model || fast_six || !anima_mixed_low_steps(mixed,size,steps) || !__atomic_load_n(&spd_ready,__ATOMIC_ACQUIRE))) ||
       (projected_grid(grid) && (!model || !anima_projected_supported(size,steps))) ||
       (first_pixels(grid) && (steps!=2 || !anima_preview_grids_supported(first_pixels(grid)/8,size/8))) || (precision && !model) ||
       ((disabled_kernels&DRAW_TEXT_PANELS) && !precision) ||
       (grid==GRID_SOTE_MIXED && (model || !tiny || size!=512 || steps!=4)) ||
       (decoder && (!model || !__atomic_load_n(&taew_ready,__ATOMIC_ACQUIRE))) ||
       (tiny && (model || !__atomic_load_n(&tiny_ready,__ATOMIC_ACQUIRE))) ||
       !__atomic_load_n(model?&anima_ready:&assets_ready,__ATOMIC_ACQUIRE) || !anime_claim())return -1;
    os_mutex_lock(&lock);
    strcpy(request.prompt,text);request.model=model;request.size=size;request.steps=steps;request.seed=seed;
    request.tiny=tiny;request.fast_six=fast_six;request.fresh_sampling=fresh_sampling;request.cold_text=cold_text;request.disabled_kernels=disabled_kernels;request.decoder=decoder;request.style=model?style:ANIMA_STYLE_DEFAULT;
    request.grid=grid;request.text_precision=precision;
    if(!model && !strcmp(text,reference_prompt[SCENE_PORTRAIT]))request.style=ANIMA_STYLE_COOL;
    request.id=next_id;
    queued=1;os_mutex_unlock(&lock);
    return 0;
}
static uint64_t probe_now(void){return sys_time_get_us();}
static void probe_phase(unsigned done,unsigned total)
{
    char msg[64];snprintf(msg,sizeof(msg),"Anima TNPU %u/%u",done,total);set_phase(NULL,msg);
}
static void inspect_features(void *unused,const char *name,const float *values,size_t count)
{
    (void)unused;
    if(!count)return;
    static const char digits[]="0123456789abcdef";
    char encoded[64*4+1];
    for(unsigned i=0;i<64;i++) {
        uint16_t value=anime_half(values[(size_t)i*(count-1)/63]);
        for(unsigned nibble=0;nibble<4;nibble++)
            encoded[i*4+nibble]=digits[(value>>(12-4*nibble))&15];
    }
    encoded[64*4]=0;
    IM_LOGI("ANIMA features %s %u %s",name,(unsigned)count,encoded);
}
static void inference(void *unused)
{
    (void)unused;
    for(;;) {
        os_mutex_lock(&lock);int start=queued;queued=0;os_mutex_unlock(&lock);
        if(!start){os_msleep(30);continue;}
        if(request.model==JOB_UPSCALE_FILE){
            char from[128],to[128],msg[96];
            picture_path(from,sizeof(from),request.source_id);
            picture_path(to,sizeof(to),request.id);
            set_phase(NULL,"Anima upscale to 512");
            uint64_t before=probe_now();
            int code=anime_upscale_existing(from,to);
            unsigned ms=(unsigned)((probe_now()-before)/1000);
            if(!code)publish_picture(request.id);
            IM_LOGI("ANIME upscale file rc=%d source=%u id=%u ms=%u",code,request.source_id,request.id,ms);
            if(!code)snprintf(msg,sizeof(msg),"已保存 art%06u.bmp   %u ms",request.id,ms);
            set_phase(NULL,code?"图像放大失败":msg);anime_release();continue;
        }
        if(request.model==8 || request.model==9 || request.model==JOB_TEXT_PANELS){
            char prompt[1024];
            int code=anime_prompt(ANIMA_DIR,reference_prompt[SCENE_PORTRAIT],prompt,sizeof(prompt));
            if(!code)code=anime_style_apply(ANIMA_STYLE_COOL,prompt,sizeof(prompt));
            AnimeOptions test={.directory=ANIMA_DIR,.prompt=prompt,.resident_budget=ANIMA_FEATURE_BYTES,
                               .progress=set_phase,.anima_prompt_cache=&previous_prompt};
            if(!code){
                IM_LOGI("ANIMA text bench prompt %s",prompt);
                if(request.model==8)code=anima_prompt_benchmark(&test,probe_now);
                else if(request.model==JOB_TEXT_PANELS){
                    int faster=0;
                    code=anima_text_panel_benchmark(&test,probe_now,&faster);
                    __atomic_store_n(&shared_text_ready,!code && faster,__ATOMIC_RELEASE);
                }
#if defined(__riscv_xingenicaie)
                else code=anima_text_pair_benchmark(&test,probe_now);
#else
                else code=-1;
#endif
            }
            IM_LOGI("ANIME %s rc=%d",request.model==8?"textbench":request.model==JOB_TEXT_PANELS?"textpanelbench":"textpairbench",code);
            set_phase(NULL,code?"检查失败":"就绪");anime_release();continue;
        }
        if(request.model==JOB_KV_PRIME || request.model==JOB_KV_SMALL || request.model==JOB_KV_LARGE){
            int rc=0;
            if(request.model==JOB_KV_PRIME){
                char prompt[1024];
                rc=anime_prompt(ANIMA_DIR,reference_prompt[SCENE_PLATFORM],prompt,sizeof(prompt));
                if(!rc)rc=anime_style_apply(ANIMA_STYLE_ACADEMY,prompt,sizeof(prompt));
                AnimeOptions test={.directory=ANIMA_DIR,.prompt=prompt,.size=256,.resident_budget=ANIMA_FEATURE_BYTES,
                                   .progress=set_phase,.anima_prompt_cache=&previous_prompt,.anima_prepared_text=&prepared_text,
                                   .anima_text_precision=ANIMA_TEXT_INT8_BOTH,.anima_text_panels=1};
                if(!rc)rc=anima_prompt_benchmark(&test,probe_now);
            }else anima_probe_scratch(request.model==JOB_KV_LARGE?8U*1024*1024:0);
            IM_LOGI("ANIMA kv done rc=%d",rc);
            set_phase(NULL,"就绪");anime_release();continue;
        }
        if(request.model>=JOB_SHORT_BENCH && request.model<=JOB_SHORT_ON){
            int rc=0;
            if(request.model==JOB_SHORT_BENCH)rc=an_short_bench();
            unsigned mask=an_short_control(!rc && request.model!=JOB_SHORT_OFF);
            IM_LOGI("ANIMA short done rc=%d mask=%u",rc,mask);
            set_phase(NULL,"就绪");anime_release();continue;
        }
        if(request.model==7){
            AnimeOptions test={.directory=ANIMA_DIR,.output=ANIMA_DIR "/DCTEST.BMP",.size=512,
                .anima_decoder=request.decoder,.decoder_whole_maps=request.whole_maps,
                .resident_budget=ANIMA_FEATURE_BYTES,.progress=set_phase};
            AnimeResult stats={0};
            unsigned jobs=anime_tnpu_jobs();uint64_t before=probe_now();
            struct stat saved;
            int code=-1;
            /* FatFs cannot rename over the previous diagnostic BMP. */
            if(stat(test.output,&saved)==0 && remove(test.output)) {
                snprintf(stats.error,sizeof(stats.error),"remove previous decoder test image");
            }else{
                code=anima_decoder_benchmark(&test,&stats);
            }
            IM_LOGI("ANIMA decoder mode=%u ms=%u jobs=%u peak=%u read_MiB=%u write_MiB=%u policy=%s error=%s",
                (unsigned)test.anima_decoder,(unsigned)((probe_now()-before)/1000),anime_tnpu_jobs()-jobs,
                (unsigned)stats.peak_feature_bytes,(unsigned)(stats.spill_reads>>20),(unsigned)(stats.spill_writes>>20),
                test.decoder_whole_maps?"whole":"auto",stats.error);
            IM_LOGI("ANIME decodebench rc=%d",code);
            set_phase(NULL,code?"检查失败":"就绪");anime_release();continue;
        }
        if(request.model==5 || request.model==10 || request.model==11 || request.model==12){
            AnimeOptions test={.directory=ANIMA_DIR,.prompt=reference_prompt[SCENE_PLATFORM],
                .size=request.size,.seed=20261120,.resident_budget=ANIMA_FEATURE_BYTES,.progress=set_phase,
                .anima_dit_budget=dit_budget(request.size),.input_pack_benchmark=request.model==10,
                .state_benchmark=request.model==11,.attention_benchmark=request.model==12};
            int code=anima_block_benchmark(&test);
            IM_LOGI("ANIME ditbench rc=%d",code);
            set_phase(NULL,code?"检查失败":"就绪");anime_release();continue;
        }
        if(request.model==3 || request.model==4 || request.model==6 || request.model==JOB_TEXT_PACK){
            const char *action="benchmark";
            set_phase(NULL,request.model==3?"卷积测速":"准备加速权重");
            int code;
            if(request.model==JOB_TEXT_PACK){action="textpack";code=anime_text_prepare_files(&prepared_text,ANIMA_DIR);}
            else if(request.model==6){action="ditpack";code=anima_build_panels();}
            else if(request.model==4){action="pack";code=anime_build_panels();}
            else code=anime_benchmark();
            IM_LOGI("ANIME %s rc=%d",action,code);
            set_phase(NULL,code?"检查失败":"就绪");anime_release();continue;
        }
        if(request.model==2) {
            AnimaProbeResult result={0};
            unsigned before=anime_tnpu_jobs();
            int tile=anima_probe_vae_tile();
            unsigned tile_jobs=anime_tnpu_jobs()-before;
            IM_LOGI("ANIMA VAE tile rc=%d jobs=%u values=4048",tile,tile_jobs);
            before=anime_tnpu_jobs();
            uint64_t time=probe_now();
            int code=tile || tile_jobs!=2 ? -3 : anima_probe(ANIMA_DIR "/probe.apb",probe_now,probe_phase,&result);
            IM_LOGI("ANIMA probe rc=%d groups=%u wrong=%u jobs=%u workspace=%u compute_ms=%lu read_ms=%lu elapsed_ms=%lu",
                    code,result.groups,result.wrong_groups,anime_tnpu_jobs()-before,result.workspace,
                    (unsigned long)(result.compute_us/1000),(unsigned long)(result.read_us/1000),
                    (unsigned long)((probe_now()-time)/1000));
            set_phase(NULL,code?"Anima TNPU 校验失败":"Anima TNPU 校验成功");anime_release();continue;
        }
        char translated[1024],path[128],msg[175];
        picture_path(path,sizeof(path),request.id);
        set_phase(NULL,"处理提示词");
        if(anime_prompt(request.model?ANIMA_DIR:ANIME_DIR,request.prompt,translated,sizeof(translated))) {
            set_phase(NULL,"提示词转换失败，请检查词典或换一种描述");anime_release();continue;
        }
        if(anime_style_apply(request.style,translated,sizeof(translated))) {
            set_phase(NULL,"画风和提示词过长，请缩短后再画");anime_release();continue;
        }
        printf("ANIME prompt %s\n",translated);
        AnimeOptions opt={.directory=request.model?ANIMA_DIR:ANIME_DIR,.prompt=translated,.output=path,.size=request.size,
            .steps=request.steps,.seed=request.seed,.resident_budget=request.model?ANIMA_FEATURE_BYTES:12U*1024*1024,
            .progress=set_phase,.resume=!request.fresh_sampling,.tiny_preview=request.tiny,.anima_fast_six=request.fast_six,.anima_cold_eight=request.fresh_sampling && request.steps==8,
            .anima_progressive=mixed_mode(request.grid),.anima_projected=projected_grid(request.grid),
            .upscale_512=request.grid==GRID_UPSCALE || first_pixels(request.grid),
            .anima_first_pixels=first_pixels(request.grid),.anima_text_precision=request.text_precision,
            .anima_text_panels=(request.disabled_kernels&DRAW_TEXT_PANELS)!=0,
            .anima_prepared_text=(request.disabled_kernels&DRAW_RAW_TEXT)?NULL:&prepared_text,
            .anima_async_weights=(request.disabled_kernels&DRAW_ASYNC_WEIGHTS)!=0,
            .anima_group_weights=(request.disabled_kernels&DRAW_GROUP_WEIGHTS)!=0,
            .sote_mixed=request.grid==GRID_SOTE_MIXED,
            .anima_prompt_cache=request.model && !request.cold_text?&previous_prompt:NULL,
            .anima_mixed_cache=request.model && mixed_mode(request.grid) && !request.fresh_sampling &&
                !(request.disabled_kernels&~(DRAW_TEXT_PANELS|DRAW_ASYNC_WEIGHTS|DRAW_GROUP_WEIGHTS|DRAW_EXTENT_READS|DRAW_RAW_TEXT|DRAW_SCALAR_OUTPUT|DRAW_STOCK_SPATIAL|DRAW_NO_RESIDENT))?&previous_mixed:NULL,
            .anima_dit_budget=request.model?dit_budget(request.size):0,
            .anima_decoder=request.decoder,.buffered_state=(request.disabled_kernels&DRAW_BUFFER_STATE)!=0,
            .staged_attention=(request.disabled_kernels&DRAW_STAGE_ATTENTION)!=0};
        if(request.model && request.size==128 && request.steps==1)opt.trace=inspect_features;
        AnimeResult stats;
        uint64_t begin=sys_time_get_us();
        unsigned before=anime_tnpu_jobs(),before_depth=an_depth_jobs(),before_mlp=an_mlp_stream_tiles();
        unsigned before_depth_host=an_depth_host_jobs();
        unsigned before_spatial=an_spatial_200_jobs();
        unsigned before_resident=an_resident_jobs(),before_short=an_short_jobs();
        int resident_off=(request.disabled_kernels&DRAW_NO_RESIDENT)!=0;
        int previous_resident=resident_off?an_resident_allow(0):0;
        int spatial_off=(request.disabled_kernels&DRAW_STOCK_SPATIAL)!=0;
        int previous_spatial=spatial_off?an_spatial_200_allow(0):0;
        uint64_t before_projection=an_projection_vectors();
        int projection_off=(request.disabled_kernels&DRAW_SCALAR_OUTPUT)!=0;
        int previous_projection=projection_off?an_projection_allow(0):0;
        int depth_off=(request.disabled_kernels&DRAW_NO_DEPTH)!=0;
        int mlp_off=(request.disabled_kernels&DRAW_NO_MLP)!=0;
        int half_off=(request.disabled_kernels&DRAW_NO_HALF)!=0;
        int input_off=(request.disabled_kernels&DRAW_NO_INPUT)!=0;
        AnInputPolicy previous_input=input_off?an_input_allow(AN_INPUT_STOCK):AN_INPUT_AUTO;
        AnInputPackStats input_before=an_input_stats();
        unsigned input_mask=an_input_mask();
        int previous_depth=depth_off?an_depth_allow(0):0;
        int previous_mlp=mlp_off?an_mlp_stream_allow(0):0;
        int previous_half=half_off?an_half_allow(AN_HALF_STOCK):AN_HALF_AUTO;
        unsigned before_half=an_half_calls(),half_mask=an_half_mask();
        int extent_reads=(request.disabled_kernels&DRAW_EXTENT_READS)!=0;
        unsigned previous_extent=anime_fat_extent_set_limit(extent_reads?512U*1024U:0);
        if(extent_reads)anime_fat_meter_start();
        int rc=request.model?anima_generate(&opt,&stats):anime_generate(&opt,&stats);
        if(extent_reads){
            AnimeFatReadStats io=anime_fat_meter_stop();
            printf("ANIMA extent reads direct=%u widened=%u sectors=%u\n",io.direct,io.widened,io.sectors);
        }
        anime_fat_extent_set_limit(previous_extent);
        unsigned sec=(unsigned)((sys_time_get_us()-begin)/1000000ULL);
        if(depth_off)an_depth_allow(previous_depth);
        if(projection_off)an_projection_allow(previous_projection);
        if(spatial_off)an_spatial_200_allow(previous_spatial);
        if(resident_off)an_resident_allow(previous_resident);
        if(mlp_off)an_mlp_stream_allow(previous_mlp);
        if(half_off)an_half_allow(previous_half);
        AnInputPackStats input_after=an_input_stats();
        if(input_off)an_input_allow(previous_input);
        if(request.model){
            printf("ANIMA spatial draw jobs=%u forced_off=%u\n",an_spatial_200_jobs()-before_spatial,(unsigned)spatial_off);
            printf("ANIMA short draw jobs=%u\n",an_short_jobs()-before_short);
            printf("ANIMA resident draw jobs=%u mask=%u forced_off=%u\n",an_resident_jobs()-before_resident,
                   an_resident_shapes(),(unsigned)resident_off);
            printf("ANIMA projection draw vectors=%llu mask=%u forced_off=%u\n",
                   (unsigned long long)(an_projection_vectors()-before_projection),an_projection_mask(),(unsigned)projection_off);
            IM_LOGI("ANIMA depth draw jobs=%u mask=%u forced_off=%u",an_depth_jobs()-before_depth,an_depth_shapes(),depth_off);
            IM_LOGI("ANIMA depth host draw jobs=%u mask=%u",an_depth_host_jobs()-before_depth_host,an_depth_host_shapes());
            unsigned word=input_after.word_strips-input_before.word_strips,tiled=input_after.tiled_strips-input_before.tiled_strips;
            IM_LOGI("ANIMA input draw calls=%u mask=%u forced_off=%u",word+tiled,input_mask,input_off);
            char counters[160];
            snprintf(counters,sizeof(counters),"ANIMA input work strips=%u word=%u tiled=%u bytes=%llu optimized=%llu",
                     input_after.strips-input_before.strips,word,tiled,(unsigned long long)(input_after.bytes-input_before.bytes),
                     (unsigned long long)(input_after.optimized_bytes-input_before.optimized_bytes));
            IM_LOGI("%s",counters);
            const AnimaStateTraffic *state=&stats.state_traffic;
            unsigned state_mask=(state->read_bytes>state->prefix_read_bytes?1U:0U)|(state->prefix_read_bytes?2U:0U);
            IM_LOGI("ANIMA state draw rows=%u mask=%u forced_off=%u",state->rows,state_mask,opt.buffered_state);
            snprintf(counters,sizeof(counters),"ANIMA state work read=%llu write=%llu prefix_read=%llu prefix_write=%llu",
                     (unsigned long long)state->read_bytes,(unsigned long long)state->write_bytes,
                     (unsigned long long)state->prefix_read_bytes,(unsigned long long)state->prefix_write_bytes);
            IM_LOGI("%s",counters);
            IM_LOGI("ANIMA ordered draw calls=%u mask=%u forced_off=%u",an_half_calls()-before_half,half_mask,half_off);
            const AnimaAttentionTraffic *attention=&stats.attention_traffic;
            IM_LOGI("ANIMA attention draw qk=%u pv=%u mask=%u forced_off=%u",attention->score_tiles,
                    attention->value_tiles,an_attention_output_mask(),opt.staged_attention);
            snprintf(counters,sizeof(counters),"ANIMA attention work scores=%llu values=%llu",
                     (unsigned long long)attention->score_values,(unsigned long long)attention->value_products);
            IM_LOGI("%s",counters);
            IM_LOGI("ANIMA mlp draw tiles=%u mask=%u forced_off=%u",an_mlp_stream_tiles()-before_mlp,an_mlp_stream_mask(),mlp_off);
        }
        IM_LOGI("ANIME result rc=%d seconds=%u jobs=%u peak_features=%u weight_MiB=%lu spill_read_MiB=%lu spill_write_MiB=%lu path=%s error=%s",
               rc,sec,anime_tnpu_jobs()-before,(unsigned)stats.peak_feature_bytes,
               (unsigned long)(stats.weight_bytes>>20),(unsigned long)(stats.spill_reads>>20),
               (unsigned long)(stats.spill_writes>>20),path,stats.error);
        if(rc)snprintf(msg,sizeof(msg),"生成失败: %.120s",stats.error);
        else {
            publish_picture(request.id);
            snprintf(msg,sizeof(msg),"已保存 art%06u.bmp   %u 分 %u 秒",request.id,sec/60,sec%60);
        }
        set_phase(NULL,msg);anime_release();
    }
}
static void touch_read(lv_indev_t *dev,lv_indev_data_t *out)
{
    (void)dev;
    static lv_indev_state_t held=LV_INDEV_STATE_RELEASED;
    im_input_event_t ev;
    if(touch && im_input_read(touch,&ev,0U)==IM_OK) {
        held=im_touch_event_is_release(&ev)?LV_INDEV_STATE_RELEASED:LV_INDEV_STATE_PRESSED;
        out->point.x=ev.pos.x;out->point.y=ev.pos.y;
    }
    out->state=held;
}
static void show_picture(unsigned id)
{
    char path[128];picture_path(path,sizeof(path),id);
    unsigned display_w=lv_display_get_horizontal_resolution(NULL),display_h=lv_display_get_vertical_resolution(NULL);
    if(display_w<=32 || display_h<=310)return;
    unsigned limit=display_w-32,dim=0;
    if(limit>display_h-310)limit=display_h-310;
    if(limit>448)limit=448;
    uint16_t *dst=anime_preview_bmp(path,limit,&dim);
    if(!dst)return;
    if(preview_pixels)lv_image_cache_drop(&preview);
    uint16_t *old=preview_pixels;
    preview_pixels=dst;
    memset(&preview,0,sizeof(preview));
    preview.header.magic=LV_IMAGE_HEADER_MAGIC;preview.header.cf=LV_COLOR_FORMAT_RGB565;
    preview.header.w=dim;preview.header.h=dim;preview.header.stride=dim*2;
    preview.data_size=dim*dim*2;preview.data=(const uint8_t *)dst;
    lv_image_set_src(view,&preview);lv_obj_invalidate(view);free(old);
}
static void submit_ui(void)
{
    chat_kb_commit_pending();lv_obj_add_flag(keyboard,LV_OBJ_FLAG_HIDDEN);
    const char *text=lv_textarea_get_text(textarea);
    for(unsigned i=0;i<sizeof(demo)/sizeof(demo[0]);i++)if(!strcmp(text,demo[i])){text=reference_prompt[i];break;}
    if(strlen(text)>=sizeof(request.prompt)){
        lv_label_set_text(status_text,"提示词过长，请缩短后再画");return;
    }
    AnimaDecoder decoder=ANIMA_VAE_ORIGINAL;
    if(chosen_model && __atomic_load_n(&taew_ready,__ATOMIC_ACQUIRE)){
        if((chosen_steps==6 && chosen_grid==GRID_NATIVE) || (chosen_grid==GRID_SHORT_MIXED && chosen_short_taew))
            decoder=ANIMA_VAE_TAEW_FULL;
        if(chosen_steps==3 || projected_grid(chosen_grid))decoder=ANIMA_VAE_TAEW_SINGLE;
    }
    int fast_text=first_pixels(chosen_grid) || (chosen_grid==GRID_UPSCALE && chosen_size==256 && chosen_steps==2);
    AnimaTextPrecision precision=fast_text?ANIMA_TEXT_INT8_BOTH:ANIMA_TEXT_NATIVE;
    int features=precision && __atomic_load_n(&shared_text_ready,__ATOMIC_ACQUIRE)?DRAW_TEXT_PANELS:0;
    if(chosen_model && chosen_grid==GRID_FIRST_224 && chosen_size==256 && chosen_steps==2 && decoder==ANIMA_VAE_TAEW_SINGLE)
        features|=DRAW_GROUP_WEIGHTS|DRAW_EXTENT_READS;
    if(launch(chosen_model,chosen_style,text,chosen_size,chosen_steps,chosen_seed,chosen_tiny || chosen_grid==GRID_SOTE_MIXED,chosen_model && chosen_steps==6 && chosen_grid==GRID_NATIVE,chosen_grid,0,0,features,decoder,precision))
        lv_label_set_text(status_text,(chosen_model?anima_ready:assets_ready)?"设备忙，或提示词为空":"请通过 USB 安装此模型");
}
static unsigned preferred_model(void)
{
    return !__atomic_load_n(&assets_ready,__ATOMIC_ACQUIRE) &&
           __atomic_load_n(&anima_ready,__ATOMIC_ACQUIRE);
}
static unsigned next_choice(unsigned value,const unsigned *choices,unsigned count)
{
    for(unsigned i=0;i+1<count;i++)
        if(choices[i]==value)return choices[i+1];
    return choices[0];
}
static void show_steps(void)
{
    if(first_pixels(chosen_grid))lv_label_set_text(steps_label,"快画 2");
    else if(chosen_grid==GRID_SHORT_MIXED && chosen_short_taew)lv_label_set_text_fmt(steps_label,"快画 %u",chosen_steps);
    else if(mixed_mode(chosen_grid) || chosen_grid==GRID_SOTE_MIXED)lv_label_set_text_fmt(steps_label,"混合 %u",chosen_steps);
    else if(projected_grid(chosen_grid))lv_label_set_text_fmt(steps_label,"构图 %u",chosen_steps);
    else if(chosen_model && chosen_steps==6)lv_label_set_text(steps_label,"快速 6");
    else if(chosen_model && chosen_steps==3)lv_label_set_text(steps_label,"预览 3");
    else lv_label_set_text_fmt(steps_label,"%u 步",chosen_steps);
}
static void select_model(unsigned model)
{
    chosen_tiny=!model && __atomic_load_n(&tiny_ready,__ATOMIC_ACQUIRE);
    int quick=model && __atomic_load_n(&taew_ready,__ATOMIC_ACQUIRE);
    chosen_grid=quick?GRID_FIRST_224:GRID_NATIVE;
    chosen_short_taew=0;
    chosen_model=model;chosen_steps=quick?2:model?8:chosen_tiny?3:4;
    chosen_size=quick || chosen_tiny?256:512;
    lv_label_set_text(model_label,model?"Anima-Turbo":"SoteMix");
    show_steps();
    lv_label_set_text(size_label,quick?"224转256":model?"512 px":chosen_tiny?"预览 256":"原画 512");
    if(model || __atomic_load_n(&tiny_ready,__ATOMIC_ACQUIRE))lv_obj_remove_state(lv_obj_get_parent(size_label),LV_STATE_DISABLED);
    else lv_obj_add_state(lv_obj_get_parent(size_label),LV_STATE_DISABLED);
    if(model)lv_obj_remove_flag(lv_obj_get_parent(style_label),LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(lv_obj_get_parent(style_label),LV_OBJ_FLAG_HIDDEN);
}
static void button(lv_event_t *e)
{
    static const unsigned steps[]={8,6,3,10,12},sizes[]={512,448,384,320,256,768,1024};
    unsigned id=(unsigned)(uintptr_t)lv_event_get_user_data(e);
    switch(id){
    case 0:case 1:lv_textarea_set_text(textarea,demo[id]);break;
    case 2:submit_ui();break;
    case 3:if(chosen_size==256 && chosen_grid==GRID_FIRST_224){
            chosen_grid=GRID_UPSCALE;chosen_steps=2;
            lv_label_set_text(size_label,"256转512");
        }else if(first_pixels(chosen_grid)){
            chosen_grid=chosen_grid==GRID_COARSE_FIRST?GRID_FIRST_224:
                        chosen_grid==GRID_FIRST_224?GRID_FIRST_192:GRID_COARSE_FIRST;
            lv_label_set_text_fmt(size_label,"%u转320",first_pixels(chosen_grid));
        }else if(chosen_grid==GRID_UPSCALE && chosen_size==256 && chosen_steps==3){
            chosen_grid=GRID_FIRST_224;chosen_steps=2;
            lv_label_set_text(size_label,"224转256");
        }else if(chosen_grid==GRID_UPSCALE){
            chosen_steps=chosen_steps==2?3:2;
        }else if(!chosen_model && chosen_size==512 && chosen_steps==4 && chosen_grid==GRID_NATIVE &&
              __atomic_load_n(&tiny_ready,__ATOMIC_ACQUIRE)){
            chosen_grid=GRID_SOTE_MIXED;
            lv_label_set_text(size_label,"快画 512");
        }else if(chosen_grid==GRID_SOTE_MIXED){
            chosen_grid=GRID_NATIVE;chosen_steps=6;
            lv_label_set_text(size_label,"原画 512");
        }else if(chosen_model && chosen_size<=320) {
            chosen_steps=chosen_steps==2?3:2;
            chosen_grid=GRID_PROJECTED;
        }else if(chosen_model && chosen_size==512 && chosen_steps==8 && chosen_grid==GRID_NATIVE &&
              __atomic_load_n(&spd_ready,__ATOMIC_ACQUIRE))chosen_grid=GRID_PROGRESSIVE;
        else if(chosen_grid==GRID_PROGRESSIVE){chosen_steps=6;chosen_grid=GRID_SHORT_MIXED;chosen_short_taew=0;}
        else if(chosen_grid==GRID_SHORT_MIXED && chosen_steps==6)chosen_steps=4;
        else if(chosen_grid==GRID_SHORT_MIXED && !chosen_short_taew && __atomic_load_n(&taew_ready,__ATOMIC_ACQUIRE)){
            chosen_steps=6;chosen_short_taew=1;
        }else if(chosen_grid==GRID_SHORT_MIXED){chosen_steps=6;chosen_grid=GRID_NATIVE;chosen_short_taew=0;}
        else if(chosen_model && chosen_size==384 && chosen_steps==3 && chosen_grid==GRID_NATIVE)
            chosen_grid=GRID_PROJECTED;
        else if(chosen_grid==GRID_PROJECTED && chosen_steps==3)chosen_steps=2;
        else{
            if(chosen_grid==GRID_PROJECTED)chosen_steps=3;
            chosen_grid=GRID_NATIVE;
            chosen_steps=chosen_model?next_choice(chosen_steps,steps,sizeof(steps)/sizeof(steps[0])):
                chosen_tiny?(chosen_steps>=4?2:chosen_steps+1):(chosen_steps>=8?4:chosen_steps+2);
        }
        show_steps();break;
    case 4:chosen_seed=(uint32_t)sys_time_get_us();lv_label_set_text_fmt(seed_label,"种子 %lu",(unsigned long)chosen_seed);break;
    case 5:chat_kb_toggle_mode();lv_obj_remove_flag(keyboard,LV_OBJ_FLAG_HIDDEN);break;
    case 6:model_selected_by_user=1;select_model(!chosen_model);break;
    case 7:if(chosen_size==256 && chosen_grid==GRID_FIRST_224){
            chosen_grid=GRID_FIRST_192;chosen_size=320;chosen_steps=2;
            lv_label_set_text(size_label,"192转320");show_steps();
        }else if(chosen_grid==GRID_UPSCALE && chosen_size==320){
            chosen_grid=GRID_COARSE_FIRST;chosen_steps=2;
            lv_label_set_text(size_label,"256转320");show_steps();
        }else if(chosen_model && chosen_grid!=GRID_UPSCALE && !first_pixels(chosen_grid) && anima_projected_supported(chosen_size,2)){
            chosen_grid=GRID_UPSCALE;
            if(chosen_steps!=2 && chosen_steps!=3)chosen_steps=chosen_size==384?3:2;
            lv_label_set_text_fmt(size_label,"%u转512",chosen_size);show_steps();
        }else if(chosen_model){chosen_size=next_choice(chosen_size,sizes,sizeof(sizes)/sizeof(sizes[0]));chosen_short_taew=0;
        if(chosen_size<=320){
            chosen_grid=GRID_PROJECTED;chosen_steps=2;
        }else{
            if(projected_grid(chosen_grid) && chosen_steps==2)chosen_steps=3;
            if(chosen_grid==GRID_SHORT_MIXED)chosen_steps=8;
            chosen_grid=GRID_NATIVE;
        }
        show_steps();
        lv_label_set_text_fmt(size_label,"%u px",chosen_size);}
        else if(__atomic_load_n(&tiny_ready,__ATOMIC_ACQUIRE)){
            chosen_grid=GRID_NATIVE;
            chosen_tiny=!chosen_tiny;chosen_size=chosen_tiny?256:512;chosen_steps=chosen_tiny?3:4;
            lv_label_set_text(size_label,chosen_tiny?"预览 256":"原画 512");show_steps();
        }break;
    case 8:chosen_style=(chosen_style+1)%ANIMA_STYLE_COUNT;
        lv_label_set_text(style_label,anime_style_label(chosen_style));break;
    case 9:lv_textarea_set_text(textarea,demo[SCENE_PORTRAIT]);break;
    }
}
static lv_obj_t *make_button(lv_obj_t *parent,const char *text,unsigned width,unsigned id)
{
    lv_obj_t *b=lv_button_create(parent);lv_obj_set_size(b,(int)width,43);
    lv_obj_set_style_shadow_width(b,0,0);lv_obj_set_style_bg_color(b,lv_color_hex(id==2?0x935727:0x394750),0);
    lv_obj_add_event_cb(b,button,LV_EVENT_CLICKED,(void *)(uintptr_t)id);
    lv_obj_t *l=lv_label_create(b);lv_obj_set_style_text_font(l,&lv_font_chat_sc_16,0);lv_label_set_text(l,text);lv_obj_center(l);return l;
}
static lv_obj_t *row(lv_obj_t *screen,int top)
{
    lv_obj_t *r=lv_obj_create(screen);lv_obj_remove_style_all(r);lv_obj_set_size(r,LV_PCT(95),48);
    lv_obj_align(r,LV_ALIGN_TOP_MID,0,top);lv_obj_set_flex_flow(r,LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(r,7,0);lv_obj_remove_flag(r,LV_OBJ_FLAG_SCROLLABLE);return r;
}
static void edit(lv_event_t *e)
{
    (void)e;lv_obj_remove_flag(keyboard,LV_OBJ_FLAG_HIDDEN);lv_obj_move_foreground(keyboard);
}
static void screen(void *unused)
{
    (void)unused;
    const lcd_tft050_v30a05t_pin_config_t pins={.rst=BOARD_LCD_RST,.pwr=BOARD_LCD_PWREN};
    lcd_tft050_v30a05t_set_pins(&pins);lv_init();
    if(lv_port_disp_init(lcd_tft050_v30a05t_get_panel())!=IM_OK){IM_LOGE("ANIME LCD init failed");return;}
    if(board_touch_init()==IM_OK)touch=im_input_open(BOARD_TOUCH_INPUT_NAME);
    lv_indev_t *dev=lv_indev_create();lv_indev_set_type(dev,LV_INDEV_TYPE_POINTER);lv_indev_set_read_cb(dev,touch_read);
    lv_obj_t *scr=lv_screen_active();lv_obj_set_style_bg_color(scr,lv_color_hex(0x181d22),0);
    lv_obj_set_style_text_font(scr,&lv_font_chat_sc_16,0);lv_obj_set_style_text_color(scr,lv_color_hex(0xe5e3dd),0);
    lv_obj_t *title=lv_label_create(scr);lv_label_set_text(title,"离线动漫画室");lv_obj_align(title,LV_ALIGN_TOP_LEFT,16,12);
    lv_obj_t *language=lv_obj_get_parent(make_button(scr,"中 / EN",82,5));
    lv_obj_set_height(language,34);lv_obj_align(language,LV_ALIGN_TOP_LEFT,154,5);
    textarea=lv_textarea_create(scr);lv_obj_set_size(textarea,LV_PCT(94),82);lv_obj_align(textarea,LV_ALIGN_TOP_MID,0,44);
    lv_obj_set_style_text_color(textarea,lv_color_hex(0x26313b),0);lv_textarea_set_max_length(textarea,380);
    lv_textarea_set_text(textarea,demo[__atomic_load_n(&tiny_ready,__ATOMIC_ACQUIRE)?SCENE_PORTRAIT:SCENE_PLATFORM]);
    lv_obj_add_event_cb(textarea,edit,LV_EVENT_CLICKED,NULL);
    lv_obj_t *r=row(scr,135);make_button(r,"雨夜站台",95,0);make_button(r,"黄昏街景",95,1);make_button(r,"清冷半身",90,9);
    style_label=make_button(scr,anime_style_label(chosen_style),164,8);
    lv_obj_t *style_button=lv_obj_get_parent(style_label);
    lv_obj_set_height(style_button,34);lv_obj_align(style_button,LV_ALIGN_TOP_RIGHT,-15,5);
    model_label=make_button(r,"SoteMix",128,6);
    r=row(scr,187);make_button(r,"开始画",92,2);steps_label=make_button(r,"4 步",70,3);
    seed_label=make_button(r,"种子 20261120",165,4);
    size_label=make_button(r,"512 px",95,7);
    select_model(preferred_model());
    status_text=lv_label_create(scr);lv_obj_set_width(status_text,LV_PCT(94));lv_obj_align(status_text,LV_ALIGN_TOP_MID,0,244);
    view=lv_image_create(scr);lv_obj_align(view,LV_ALIGN_TOP_MID,0,293);
    keyboard=chat_kb_create(scr,textarea,submit_ui);lv_obj_add_flag(keyboard,LV_OBJ_FLAG_HIDDEN);
    unsigned old_complete=~0U;int last_tiny=__atomic_load_n(&tiny_ready,__ATOMIC_ACQUIRE);char last[184]="";
    uint32_t previous=(uint32_t)(sys_time_get_us()/1000);
    for(;;) {
        char msg[184];unsigned done,id;
        unsigned preferred=preferred_model();
        int available=__atomic_load_n(&tiny_ready,__ATOMIC_ACQUIRE);
        if(!model_selected_by_user && (chosen_model!=preferred || (!chosen_model && available!=last_tiny)))select_model(preferred);
        last_tiny=available;
        os_mutex_lock(&lock);strcpy(msg,phase);done=(unsigned)completed;id=latest_id;os_mutex_unlock(&lock);
        if(strcmp(last,msg)){lv_label_set_text(status_text,msg);strcpy(last,msg);}
        if(done!=old_complete){old_complete=done;if(id)show_picture(id);}
        uint32_t now=(uint32_t)(sys_time_get_us()/1000);lv_tick_inc(now-previous);previous=now;
        lv_timer_handler();os_msleep(16);
    }
}
static int start_command(unsigned model,int tiny,int argc,char **argv)
{
    if(argc<5)return -1;
    int compact=!strcmp(argv[0],"animataew");
    SamplingGrid grid=GRID_NATIVE;
    if(!model && tiny && !strcmp(argv[2],"mix4"))grid=GRID_SOTE_MIXED;
    if(model && (!strcmp(argv[2],"spd8") || !strcmp(argv[2],"spd8cold")))grid=GRID_PROGRESSIVE;
    int short_cold=!strcmp(argv[2],"spd4cold") || !strcmp(argv[2],"spd6cold");
    if(model && (short_cold || !strcmp(argv[2],"spd6") || !strcmp(argv[2],"spd4")))grid=GRID_SHORT_MIXED;
    if(model && (!strcmp(argv[2],"proj2") || !strcmp(argv[2],"proj3")))grid=GRID_PROJECTED;
    if(model && (!strcmp(argv[2],"sr2") || !strcmp(argv[2],"sr3")))grid=GRID_UPSCALE;
    if(model && !strcmp(argv[2],"coarse2"))grid=GRID_COARSE_FIRST;
    if(model && !strcmp(argv[2],"g224x2"))grid=GRID_FIRST_224;
    if(model && !strcmp(argv[2],"g192x2"))grid=GRID_FIRST_192;
    int fast_six=!strcmp(argv[0],"animasix") || (compact && !strcmp(argv[2],"six"));
    const char *count=argv[2];
    if(mixed_mode(grid) || grid==GRID_SOTE_MIXED)count+=3;
    else if(grid==GRID_PROJECTED)count+=4;
    else if(grid==GRID_UPSCALE)count+=2;
    unsigned steps=first_pixels(grid)?2U:compact && fast_six?6U:(unsigned)atoi(count);
    AnimaDecoder decoder=ANIMA_VAE_ORIGINAL;
    if(compact){
        if(argc<6)return -1;
        if(!strcmp(argv[4],"full"))decoder=ANIMA_VAE_TAEW_FULL;
        else if(!strcmp(argv[4],"single"))decoder=ANIMA_VAE_TAEW_SINGLE;
        else return -1;
    }
    char prompt[510]="";size_t pos=0;
    for(int i=compact?5:4;i<argc;i++) {
        size_t len=strlen(argv[i]);if(pos+len+2>=sizeof(prompt))return -1;
        if(pos)prompt[pos++]=' ';
        memcpy(prompt+pos,argv[i],len);pos+=len;
    }
    prompt[pos]=0;
    const char *text=prompt;
    unsigned style=model?anime_style_command(&text):ANIMA_STYLE_DEFAULT;
    if(!*text || !strcmp(text,"@platform"))text=reference_prompt[SCENE_PLATFORM];
    if(!strcmp(text,"@street"))text=reference_prompt[SCENE_STREET];
    if(!strcmp(text,"@courier"))text=reference_prompt[SCENE_COURIER];
    if(!strcmp(text,"@amber"))text=reference_prompt[SCENE_AMBER];
    if(!strcmp(text,"@portrait"))text=reference_prompt[SCENE_PORTRAIT];
    char *seed_suffix;
    uint32_t seed=(uint32_t)strtoul(argv[3],&seed_suffix,10);
    int cold=0,disabled_kernels=0;
    if(!strncmp(seed_suffix,"cold",4)){cold=1;seed_suffix+=4;}
    if(!strncmp(seed_suffix,"nodepth",7)){disabled_kernels|=DRAW_NO_DEPTH;seed_suffix+=7;}
    if(!strncmp(seed_suffix,"nomlp",5)){disabled_kernels|=DRAW_NO_MLP;seed_suffix+=5;}
    if(!strncmp(seed_suffix,"nohalf",6)){disabled_kernels|=DRAW_NO_HALF;seed_suffix+=6;}
    if(!strncmp(seed_suffix,"noinput",7)){disabled_kernels|=DRAW_NO_INPUT;seed_suffix+=7;}
    if(!strncmp(seed_suffix,"bufstate",8)){disabled_kernels|=DRAW_BUFFER_STATE;seed_suffix+=8;}
    if(!strncmp(seed_suffix,"noattn",6)){disabled_kernels|=DRAW_STAGE_ATTENTION;seed_suffix+=6;}
    if(!strncmp(seed_suffix,"noup",4)){disabled_kernels|=DRAW_NO_MIXED_CACHE;seed_suffix+=4;}
    if(!strncmp(seed_suffix,"textpan",7)){disabled_kernels|=DRAW_TEXT_PANELS;seed_suffix+=7;}
    if(!strncmp(seed_suffix,"rawtxt",6)){disabled_kernels|=DRAW_RAW_TEXT;seed_suffix+=6;}
    if(!strncmp(seed_suffix,"scproj",6)){disabled_kernels|=DRAW_SCALAR_OUTPUT;seed_suffix+=6;}
    if(!strncmp(seed_suffix,"stgeom",6)){disabled_kernels|=DRAW_STOCK_SPATIAL;seed_suffix+=6;}
    if(!strncmp(seed_suffix,"nores",5)){disabled_kernels|=DRAW_NO_RESIDENT;seed_suffix+=5;}
    if(!strncmp(seed_suffix,"wtio",4)){disabled_kernels|=DRAW_ASYNC_WEIGHTS;seed_suffix+=4;}
    if(!strncmp(seed_suffix,"wtgrp",5)){disabled_kernels|=DRAW_GROUP_WEIGHTS;seed_suffix+=5;}
    if(!strncmp(seed_suffix,"wtext",5)){disabled_kernels|=DRAW_EXTENT_READS;seed_suffix+=5;}
    AnimaTextPrecision precision=ANIMA_TEXT_NATIVE;
    if(!strcmp(seed_suffix,"tq8"))precision=ANIMA_TEXT_INT8_QWEN;
    else if(!strcmp(seed_suffix,"ta8"))precision=ANIMA_TEXT_INT8_BOTH;
    else if(*seed_suffix)return -1;
    int rc=launch(model,style,text,(unsigned)atoi(argv[1]),steps,
                  seed,tiny,fast_six,grid,model && (short_cold || !strcmp(argv[2],"8cold") || !strcmp(argv[2],"spd8cold")),
                  model && cold,model?disabled_kernels:0,decoder,precision);
    im_shell_printf("ANIME launch %d\n",rc);return rc;
}
static int info(int argc,char **argv,void *unused)
{
    (void)argc;(void)argv;(void)unused;
    os_mutex_lock(&lock);im_shell_printf("ANIME ready=%d busy=%d latest=%u phase=%s jobs=%u\n",ready,owner,latest_id,phase,anime_tnpu_jobs());os_mutex_unlock(&lock);return 0;
}
static int command(int argc,char **argv,void *unused)
{
    (void)unused;return start_command(0,0,argc,argv);
}
static const im_shell_command_t gen_cmd={.name="animegen",.usage="animegen SIZE STEPS SEED PROMPT",.help="draw an offline anime illustration",.handler=command};
static int anima_command(int argc,char **argv,void *unused)
{
    (void)unused;return start_command(1,0,argc,argv);
}
static int preview_command(int argc,char **argv,void *unused){(void)unused;return start_command(0,1,argc,argv);}
static const im_shell_command_t preview_cmd={.name="sotepreview",.usage="sotepreview SIZE STEPS SEED PROMPT",.help="offline SoteMix with Tiny AutoEncoder",.handler=preview_command};
static int upscale_command(int argc,char **argv,void *unused)
{
    (void)unused;
    if(argc!=2 || !ready || argv[1][0]<'0' || argv[1][0]>'9')return -1;
    char *end;unsigned long id=strtoul(argv[1],&end,10);
    if(*end || !id || id>999999 || !anime_claim())return -1;
    os_mutex_lock(&lock);
    if(id>=next_id || next_id>999999){os_mutex_unlock(&lock);anime_release();return -1;}
    request.model=JOB_UPSCALE_FILE;request.source_id=(unsigned)id;request.id=next_id;queued=1;
    os_mutex_unlock(&lock);
    im_shell_printf("ANIME upscale start\n");return 0;
}
static const im_shell_command_t upscale_cmd={.name="animesr",.usage="animesr GALLERY_ID",.help="upscale an existing 256/320/384 image to a new 512 gallery entry",.handler=upscale_command};
static int perf_command(int argc,char **argv,void *unused)
{
    (void)unused;
    unsigned model=3;const char *action="benchmark";
    unsigned size=512;
    int whole_maps=0;
    AnimaDecoder decoder=ANIMA_VAE_ORIGINAL;
    if(!strcmp(argv[0],"animatextpair")){if(argc!=1)return -1;model=9;action="textpairbench";}
    if(!strcmp(argv[0],"animatextbench")){if(argc!=1)return -1;model=8;action="textbench";}
    if(!strcmp(argv[0],"animatextpanels")){if(argc!=1)return -1;model=JOB_TEXT_PANELS;action="textpanelbench";}
    if(!strcmp(argv[0],"animadecbench")){
        if(argc!=2 && (argc!=3 || strcmp(argv[2],"whole")))return -1;
        whole_maps=argc==3;
        if(!strcmp(argv[1],"full"))decoder=ANIMA_VAE_TAEW_FULL;
        else if(!strcmp(argv[1],"single"))decoder=ANIMA_VAE_TAEW_SINGLE;
        else if(strcmp(argv[1],"original"))return -1;
        model=7;action="decodebench";
    }
    if(!strcmp(argv[0],"animashort")){
        if(argc!=2)return -1;
        if(!strcmp(argv[1],"bench"))model=JOB_SHORT_BENCH;
        else if(!strcmp(argv[1],"off"))model=JOB_SHORT_OFF;
        else if(!strcmp(argv[1],"on"))model=JOB_SHORT_ON;
        else if(!strcmp(argv[1],"prime"))model=JOB_KV_PRIME;
        else if(!strcmp(argv[1],"small"))model=JOB_KV_SMALL;
        else if(!strcmp(argv[1],"large"))model=JOB_KV_LARGE;
        else return -1;
        action="short";
    }
    if(!strcmp(argv[0],"animabench")){
        if(argc>3 || (argc==3 && strcmp(argv[2],"input") && strcmp(argv[2],"state") && strcmp(argv[2],"attention")))return -1;
        if(argc>=2){
            if(!strcmp(argv[1],"256"))size=256;
            else if(!strcmp(argv[1],"320"))size=320;
            else if(!strcmp(argv[1],"384"))size=384;
            else if(!strcmp(argv[1],"448"))size=448;
            else if(strcmp(argv[1],"512"))return -1;
        }
        model=5;
        if(argc==3)model=!strcmp(argv[2],"attention")?12:!strcmp(argv[2],"state")?11:10;
        action="ditbench";
    }
    if(!ready || !anime_claim())return -1;
    if(!strcmp(argv[0],"sotepack")){model=4;action="pack";}
    if(!strcmp(argv[0],"animapack")){model=6;action="ditpack";}
    if(!strcmp(argv[0],"animatxtpack")){model=JOB_TEXT_PACK;action="textpack";}
    os_mutex_lock(&lock);request.model=model;request.size=size;request.decoder=decoder;request.whole_maps=whole_maps;
    queued=1;os_mutex_unlock(&lock);
    im_shell_printf("ANIME %s start\n",action);return 0;
}
static const im_shell_command_t short_cmd={.name="animashort",.usage="animashort bench|on|off",.help="short token matrix experiment",.handler=perf_command};
static const im_shell_command_t pair_cmd={.name="animatextpair",.usage="animatextpair",.help="compare stock, paired and automatic BF16 prompt encoding",.handler=perf_command};
static const im_shell_command_t text_cmd={.name="animatextbench",.usage="animatextbench",.help="compare fresh and reused conditioning for the cool portrait",.handler=perf_command};
static const im_shell_command_t panel_text_cmd={.name="animatextpanels",.usage="animatextpanels",.help="time both INT8 input layouts in both orders and compare the entire conditioning",.handler=perf_command};
static const im_shell_command_t dit_pack_cmd={.name="animapack",.usage="animapack",.help="prepare installed Anima denoiser and decoder weights on SD",.handler=perf_command};
static const im_shell_command_t text_pack_cmd={.name="animatxtpack",.usage="animatxtpack",.help="prepare installed Anima INT8 text projections on SD",.handler=perf_command};
static const im_shell_command_t dit_cmd={.name="animabench",.usage="animabench [256|320|384|448|512] [input|state|attention]",.help="compare the first DiT block at the chosen size",.handler=perf_command};
static const im_shell_command_t decode_cmd={.name="animadecbench",.usage="animadecbench original|full|single [whole]",.help="time a decoder on the installed 512px test latent",.handler=perf_command};
static const im_shell_command_t bench_cmd={.name="sotebench",.usage="sotebench",.help="compare SD convolution kernels",.handler=perf_command};
static const im_shell_command_t pack_cmd={.name="sotepack",.usage="sotepack",.help="prepare local zero-copy weights",.handler=perf_command};
static int probe_command(int argc,char **argv,void *unused)
{
    (void)argc;(void)argv;(void)unused;
    if(!ready || !anime_claim())return -1;
    os_mutex_lock(&lock);request.model=2;queued=1;os_mutex_unlock(&lock);
    im_shell_printf("ANIMA probe start\n");return 0;
}
static const im_shell_command_t anima_cmd={.name="animagen",.usage="animagen SIZE STEPS|proj2|proj3|spd4|spd6|spd8 SEED PROMPT",.help="draw with Anima-Turbo v1.1",.handler=anima_command};
static const im_shell_command_t anima_six_cmd={.name="animasix",.usage="animasix SIZE 6 SEED PROMPT",.help="draw using six points from the eight-step Anima schedule",.handler=anima_command};
static const im_shell_command_t anima_taew_cmd={.name="animataew",.usage="animataew SIZE STEPS|six|proj2|proj3|sr2|sr3|spd4|spd6|spd8 SEED full|single PROMPT",.help="draw with the compact Anima decoder",.handler=anima_command};
static const im_shell_command_t probe_cmd={.name="animaprobe",.usage="animaprobe",.help="verify the real Anima MLP tensor",.handler=probe_command};
static const im_shell_command_t inf_cmd={.name="animeinfo",.usage="animeinfo",.help="show generation status",.handler=info};
static void start(void *unused)
{
    (void)unused;
    chat_tf_init();
    struct stat st;
    if(stat("/mscblk1p0",&st)==0){
        mkdir(ANIME_DIR,0755);mkdir(ANIMA_DIR,0755);char name[120];
        do {picture_path(name,sizeof(name),next_id);if(stat(name,&st))break;latest_id=next_id++;}while(next_id<1000000);
    }
    im_shell_register_command(&gen_cmd);im_shell_register_command(&inf_cmd);im_shell_register_command(&upscale_cmd);
    im_shell_register_command(&anima_cmd);im_shell_register_command(&anima_six_cmd);im_shell_register_command(&anima_taew_cmd);
    im_shell_register_command(&probe_cmd);
    im_shell_register_command(&short_cmd);
    im_shell_register_command(&pair_cmd);
    im_shell_register_command(&text_cmd);im_shell_register_command(&panel_text_cmd);im_shell_register_command(&dit_cmd);im_shell_register_command(&dit_pack_cmd);im_shell_register_command(&decode_cmd);
    im_shell_register_command(&text_pack_cmd);
    im_shell_register_command(&bench_cmd);im_shell_register_command(&pack_cmd);im_shell_register_command(&preview_cmd);
    if(!os_thread_create("anime_compute",65536,inference,NULL))return;
    int quant_check=an_quant_aie_check();
    IM_LOGI("ANIME AIE quantization check=%d",quant_check);
    IM_LOGI("ANIME AIE exp check=%d",an_exp_aie_check());
    IM_LOGI("ANIME AIE half check=%d",an_half_aie_check());
    IM_LOGI("ANIME AIE SiLU check=%d",an_silu_aie_check());
    an_tune_ordered_half();an_tune_input_pack();
    anime_sd_tune();anime_usb_start();
    static int8_t x[32*128],w[16*128];static int32_t y[32*16];
    for(unsigned i=0;i<sizeof(x);i++)x[i]=(int8_t)((i*31U%251)-125);
    for(unsigned i=0;i<sizeof(w);i++)w[i]=(int8_t)((i*7U%217)-108);
    int bad=anime_tnpu_dot(x,w,y,32,16,128);
    if(!bad)for(unsigned t=0;t<32;t++)for(unsigned o=0;o<16;o++){
        int32_t dot=0;for(unsigned k=0;k<128;k++)dot+=(int)x[t*128+k]*w[o*128+k];
        if(dot!=y[t*16+o])bad++;
    }
    if(bad)anime_tnpu_disable();
    else {anime_tune_pointwise();an_tune_attention_output();}
    anime_refresh_assets();
    ready=1;
    os_thread_create("anime_screen",32768,screen,NULL);
    IM_LOGI("ANIME READY tnpu_check=%d jobs=%u",bad,anime_tnpu_jobs());
}
int main(void)
{
    os_mutex_init(&lock);
    return os_thread_create("anime_init",24576,start,NULL)?0:-1;
}

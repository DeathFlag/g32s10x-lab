"""Build a temporary worker/transport fixture. No real player, OS pipe, USB or network."""
from pathlib import Path
from PIL import Image,ImageDraw
import os,hashlib,subprocess
assert __debug__
d=Path(os.environ['INCLUDE6'])
app=d.parents[1]
mini=d.parent/'mini'
tests=Path(__file__).parent
def read(f):return f.read_text(encoding='utf-8-sig')
def write(f,text):Path(f).write_text(text,encoding='utf8')
def splice(s,start,end,body):
 assert s.count(start)==1 and s.count(end)==1
 return s[:s.index(start)]+body+s[s.index(end):]
def replace(s,x,y):
 assert s.count(x)==1,x
 return s.replace(x,y)
for i,(id,letter) in enumerate([(123,'A'),(456,'B')]):
 pic=Image.new('RGB',(256,256),['#083e70','#9c3600'][i])
 draw=ImageDraw.Draw(pic)
 for j in range(0,256,12):
  draw.line((j,0,255,255-j),fill='#589ed6' if not i else '#ff9135',width=3)
 draw.text((128,128),letter,fill='white',font_size=164,anchor='mm')
 pic.save(str(id)+'.cover','BMP')
 write(str(id)+'.lrc',''.join(f'[00:0{j}.00]HUB {letter} verse {j}\n' for j in range(1,4+i)))
 for ext in ('cover','lrc'):
  f=Path(f'{id}.{ext}')
  print('synthetic',f,len(f.read_bytes()),hashlib.sha256(f.read_bytes()).hexdigest())
# Compile the actual C11 v3 receiver, its LRC parser and time function.
h=read(app/'ui/core/hub_music.h')
lib=read(app/'usb_display_library.c')
sync=read(app/'usb_display_sync.inc')
write('rx.c',r'''
#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <stdio.h>
#define HUB_MUSIC_LINES 256
#define MUSIC_MAX_ART (192U*1024U)
#define MUSIC_MAX_LRC (48U*1024U)
'''+h[h.index('typedef struct {uint32_t at;'):h.index('void hub_music_local')]+
 lib[lib.index('static bool number('):lib.index('#ifdef HUB_LOCAL_MUSIC')]+r'''
typedef void *thread_ptr_t;
typedef struct {uint32_t session,generation,id;uint8_t *jpeg;char *lrc;size_t jpeg_size,lrc_size;unsigned want;} hub_download_t;
static hub_local_song_t local;
static struct {unsigned cache,lines,art_bytes,sd;} stats;
static int offset,opacity;
static unsigned revision;
static char title[144],artist[144],*lyrics;
static void *background;
static hub_verse_t verses[256];
#define hub_music_local(x) ((void)0)
#define hub_music_invalidate() ((void)0)
#define hub_catalog_fetch(x,y) abort()
#define os_enter_critical() ((void)0)
#define os_exit_critical() ((void)0)
#define os_thread_join(x,y) abort()
#define prefer_override(x) false
#define read_track(i,s,p,n) 0
#define hub_catalog_online() false
#define os_thread_create(a,b,c,d) NULL
'''+sync[:sync.index('static bool sync_tick')]+r'''
void snapshot(unsigned now, unsigned *o) {
    o[0]=sync_pc.session; o[1]=sync_pc.gen; o[2]=sync_pc.online_id;
    o[3]=sync_time(now); o[4]=sync_pc.flags; o[5]=(unsigned)sync_pc.jpeg_size;
    o[6]=stats.lines; o[7]=~digest32(~0U,sync_pc.jpeg,sync_pc.jpeg_size);
    o[8]=stats.lines?~digest32(~0U,(uint8_t*)verses[0].text,strlen(verses[0].text)):0;
    if(!o[0])assert(!lyrics&&!sync_pc.jpeg&&!sync_pc.part&&!local.id);
}
''')
source=read(mini/'source.hpp')
source=splice(source,'    bool alive(','    void clear()', '    bool alive(uint32_t p,uint32_t){return p==42;}\n')
source=replace(source,'localDir()/L"NetEase/CloudMusic/cloudmusic.elog"','L"fixture.empty"')
source=replace(source,'        if(track.gen&&track.gen!=parsed){',r'''
        auto ev=[&](const string& v){event("[42:1:1/1:"+std::to_string(clk)+":x] 【playing】,"+v);};
        if(!begun){
            begun=true;
            ev(R"("native播放资源load完成，开始播放",{"songId":"123","songDuration":90000})");
            ev(R"("native播放state",1,"123_X")");track.title="A";
            ev(R"("setPlayingPosition",2)");
            ev(R"("native播放state",2,"123_X")");
            assert(valid&&track.id==123&&at(clk)==2000);
        }
        if(!queued&&clk>=53000){
            queued=true;
            ev(R"("native播放资源load完成，开始播放",{"songId":"456","songDuration":90000})");
            loadAt=clk;
        }
        if(!late&&clk>=67000){
            late=true;
            if(scenario==23)ev(R"("native播放state",1,"456_Y")");
            ev(R"("setPlayingPosition",5)");
            ev(R"("native播放state",1,"123_X")");
            assert(!valid&&!playing);
            printf("late case=%d t=%lu play=%d seek=1 retiredA=1 valid=%d\n",scenario,clk-50000,scenario==23,valid);
            if(scenario==25){
                ev(R"("native播放资源load完成，开始播放",{"songId":"456","songDuration":90000})");
                ev(R"("setPlayingPosition",3)");assert(!valid);
                ev(R"("native播放state",1,"456_Z")");track.title="B";
                assert(valid&&track.gen==2&&playing&&at(clk)==3000);
            }
        }
        if(scenario==25&&clk>=70000&&!paused){
            ev(R"("native播放state",2,"456_Z")");paused=true;assert(valid&&!playing);
        }
        if(scenario==25&&clk>=72000&&!sought){
            ev(R"("setPlayingPosition",8)");sought=true;assert(!playing&&at(clk)==8000);
        }
        if(scenario==25&&clk>=74000&&!resumed){
            assert(at(clk)==8000);ev(R"("native播放state",1,"456_Z")");resumed=true;assert(playing);
        }
        if(track.gen&&track.gen!=parsed){''')
source=replace(source,'namespace hub {',r'''#include <cassert>
namespace hub {
DWORD clk=50000,loadAt;
int scenario;
bool begun,queued,late,paused,sought,resumed;
#define GetTickCount() hub::clk
''')
write('source.hpp',source)
assets=replace(read(mini/'assets.hpp'),'localDir()/L"G32_Console/music"','fs::path(".")')
assets=splice(assets,'        std::call_once','    void load(',r'''        if(result.t.gen!=track.gen)result={};
        result.retry(GetTickCount(),restored);
        result.t=track;result.done=false;++epoch;++jobs;
        load(result,have,epoch);
    }
''')
write('assets.hpp',assets)
# Real packetization and broker validation. Replace only discovery and pipe I/O.
link=read(mini/'transport.hpp').replace('../display/ipc.hpp','ipc.hpp')
link=splice(link,'    int discover(','    unsigned send(',r'''    int discover(bool needBulk){
        close();
        if(!needBulk)return 11;
        pipe=HANDLE(42);sid=700+ ++opens;
        return send(5,0,{})?0:10;
    }
''')
link=replace(link,'if(pipe!=INVALID_HANDLE_VALUE)CloseHandle(pipe);','')
write('transport.hpp',link)
broker=splice(read(d/'broker.hpp'),'    explicit Broker','    void drop()',r'''    explicit Broker(Wire& p) : port(p) { connected=true;last=clk; }
''')
broker=replace(broker,'        CloseHandle(pipe);','')
write('broker.hpp',broker)
worker=read(mini/'main.cpp')
write('worker.inc',worker[worker.index('struct Transfer {'):worker.index('} // namespace hub')])
write('test.cpp',read(tests/'Assets.cpp'))
Path('fixture.empty').touch()
write('assets.cmd',r'''@echo off
call "%VCT6%" >nul || exit /b 1
cl /nologo /std:c11 /MT /O2 /utf-8 /c rx.c || exit /b 2
cl /nologo /std:c++20 /MT /O2 /EHsc /utf-8 /DUNICODE /D_UNICODE /I"%INCLUDE6%" test.cpp rx.obj windowsapp.lib ole32.lib user32.lib shell32.lib /link /Brepro /out:Assets.exe || exit /b 3
''')
subprocess.run(['cmd.exe','/d','/c','assets.cmd'],check=True)
print('fixture exe sha256',hashlib.sha256(Path('Assets.exe').read_bytes()).hexdigest(),flush=True)
for k in (23,24,25):
 subprocess.run(['.\\Assets.exe',str(k)],check=True)

#pragma once
#include <windows.h>
#include <dwmapi.h>
#include <vector>
#include <algorithm>
#pragma comment(lib,"dwmapi")
namespace hub {
// Optional restriction for attended panel checks. This cannot create a
// capture item. Only exact, opaque, synthetic frames can pass the filter.
struct ChartGuard {
    HWND window{};
    HANDLE process{};
    DWORD pid{};
    ~ChartGuard(){if(process)CloseHandle(process);}
    bool attach(HWND h){
        if(!h || window || !GetWindowThreadProcessId(h,&pid))return false;
        window=h;
        process=OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
        return process && visible();
    }
    unsigned current() const {
        return unsigned(reinterpret_cast<ULONG_PTR>(GetPropW(window,L"HubChartId")));
    }
    bool visible() const {
        DWORD windowPid=0;
        RECT r{},target{2560,0,3040,854};
        MONITORINFO mi{sizeof(mi)};
        if(!window || !GetWindowThreadProcessId(window,&windowPid) || windowPid!=pid ||
           WaitForSingleObject(process,0)!=WAIT_TIMEOUT || !IsWindowVisible(window) || IsIconic(window) ||
           !GetWindowRect(window,&r) || !EqualRect(&r,&target) ||
           !GetMonitorInfoW(MonitorFromWindow(window,MONITOR_DEFAULTTONULL),&mi) ||
           (mi.dwFlags&MONITORINFOF_PRIMARY) || !EqualRect(&mi.rcMonitor,&target))return false;
        for(auto h=GetTopWindow(nullptr);h;h=GetWindow(h,GW_HWNDNEXT)){
            if(h==window)return current()==101 || current()==202;
            if(!IsWindowVisible(h) || IsIconic(h))continue;
            DWORD cloaked=0;
            if(SUCCEEDED(DwmGetWindowAttribute(h,DWMWA_CLOAKED,&cloaked,sizeof cloaked)) && cloaked)continue;
            RECT overlap{};
            if(!GetWindowRect(h,&r) || IntersectRect(&overlap,&r,&target))return false;
        }
        return false;
    }
    static void pattern(std::vector<ULONG>& rgb,unsigned id,unsigned serial){
        rgb.assign(480*854,id==101?0xd52b28:0x0b8edb);
        auto box=[&](unsigned x,unsigned y,unsigned w,unsigned h,ULONG value){
            for(unsigned i=y;i<y+h;++i)std::fill_n(&rgb[480*i+x],w,value);
        };
        box(0,0,56,56,0xff0000);box(424,0,56,56,0x00ff00);
        box(0,798,56,56,0x0000ff);box(424,798,56,56,0xffff00);
        const unsigned glyph[][7]={{14,17,17,17,17,17,14},{4,12,4,4,4,4,14},
            {14,17,1,2,4,8,31},{14,17,17,31,17,17,17},{30,17,17,30,17,17,30}};
        unsigned digit=id/100;
        const unsigned label[]={digit+2,digit,0,digit};
        for(unsigned i=0;i<4;++i)for(unsigned y=0;y<7;++y)for(unsigned x=0;x<5;++x)
            if(glyph[label[i]][y]&(16>>x))box(74+84*i+x*13,256+y*13,13,13,0xffffff);
        for(unsigned bit=0;bit<10;++bit)box(80+32*bit,470,30,30,(serial>>bit)&1?0xffffff:0);
        box(serial*13%440,575,40,34,0xebe0c8);
    }
    static bool matches(const std::vector<ULONG>& data,unsigned id){
        if(data.size()!=480*854 || (id!=101 && id!=202))return false;
        unsigned serial=0;
        for(unsigned i=0;i<10;++i)if((data[484*480+95+i*32]&0xffffff)==0xffffff)serial|=1u<<i;
        std::vector<ULONG> expected;
        pattern(expected,id,serial);
        for(size_t i=0;i<expected.size();++i)if((data[i]&0xffffff)!=expected[i])return false;
        return true;
    }
};
inline ChartGuard chartGuard;
} // namespace hub

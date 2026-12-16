// Offline. No device enumeration, capture, installer or browser.
#ifdef NDEBUG
#error Assertions required
#endif
#define HUB_MIRROR_ONLY
#define WINRT_NO_SOURCE_LOCATION
#define NOMINMAX
#include "view.hpp"
#include <shellapi.h>
#include <cassert>
#include "maintenance.hpp"
static int opens;
static HINSTANCE fakeOpen(HWND,LPCWSTR verb,LPCWSTR link,LPCWSTR,LPCWSTR,int){
    assert(!wcscmp(verb,L"open"));
    assert(!wcscmp(link,L"https://github.com/VirtualDrivers/Virtual-Display-Driver/releases/tag/26.12.3"));
    ++opens;
    return HINSTANCE(INT_PTR(33));
}
#define ShellExecuteW fakeOpen
#include "connection_help.hpp"
#undef ShellExecuteW
using namespace hub;
int main(){
    _set_error_mode(_OUT_TO_STDERR);
    State s;
    Physical p{Board::absent};
    auto expect=[&](const wchar_t* text,Bulk probe=Bulk::unknown){
        assert(videoAdvice(p,s,probe).find(text)!=wstring::npos);
    };
    expect(L"未接");
    s.board=p.board=Board::present;
    s.hid=Hid::manual;
    expect(L"AUTO");
    s.hid=Hid::ready;
    expect(L"未正常绑定");
    p.winusb=true;
    expect(L"GUID");
    p.bound=true;
    expect(L"占用",Bulk::busy);
    expect(L"独占打开通过",Bulk::opened);
    assert(wcsstr(vddAdvice(Vdd::absent),L"未检测到"));
    assert(wcsstr(vddAdvice(Vdd::mismatch),L"版本"));
    s.bulk=Bulk::bound;
    View v{s};
    assert(v.item(Help).enabled && v.item(Guide).enabled && v.item(MirrorSelect).enabled);
    for(auto id:{Install,Remove,Skip})assert(!v.item(id).visible && !v.item(id).enabled);
    s.adapter=hub::Adapter::ready;
    assert(!s.video() && !s.eligible(Action::install));
    s.mirrorName=L"Test";
    assert(s.video() && View{s}.item(MirrorStop).enabled);
    expect(L"跳过独占");
    assert(probeVideo(p,s)==Bulk::unknown);
    Controls ctl{nullptr,nullptr,{},nullptr};
    ConnectionHelp help{ctl};
    auto instance=GetModuleHandleW(nullptr);
    help.popup=CreateDialogParamW(instance,MAKEINTRESOURCEW(HUB_CHECK_DIALOG),nullptr,
                                 ConnectionHelp::dialog,LPARAM(&help));
    assert(help.popup && !opens);
    SendMessageW(help.popup,WM_COMMAND,HUB_RECHECK,LPARAM(GetDlgItem(help.popup,HUB_RECHECK)));
    assert(help.pending && !opens);
    SendMessageW(help.popup,WM_COMMAND,HUB_OFFICIAL,0);
    assert(!opens);
    SendMessageW(GetDlgItem(help.popup,HUB_OFFICIAL),BM_CLICK,0,0);
    assert(opens==1);
    DestroyWindow(help.popup);
    assert(!help.popup);
    puts("PASS mirror-only, no VDD, USB diagnostics, stop available, explicit link only");
}

#pragma once
#include "connection_ids.h"
#include "maintenance.hpp"

namespace hub {
inline constexpr wchar_t vddPage[]=L"https://github.com/VirtualDrivers/Virtual-Display-Driver/releases/tag/26.12.3";
enum class Vdd { unknown, absent, multiple, mismatch, stopped, ready };
inline Vdd inspectVdd(){
    DeviceList roots(L"ROOT");
    Vdd result=Vdd::absent;
    bool ok=roots.each([&](const wstring&){
        if(!same(roots.prop(DEVPKEY_Device_HardwareIds,true),L"Root\\MttVDD"))return;
        if(result!=Vdd::absent){result=Vdd::multiple;return;}
        if(!same(roots.prop(DEVPKEY_Device_Class),L"Display") ||
           !same(roots.prop(DEVPKEY_Device_DriverProvider),L"MikeTheTech") ||
           roots.prop(DEVPKEY_Device_DriverVersion)!=L"26.12.3.103")result=Vdd::mismatch;
        else result=roots.ok()?Vdd::ready:Vdd::stopped;
    });
    return ok?result:Vdd::unknown;
}
inline const wchar_t* vddAdvice(Vdd v){
    switch(v){
    case Vdd::absent:return L"未检测到可选 VDD。需要扩展时再按指南从官网下载。";
    case Vdd::multiple:return L"发现多个 VDD，请先核实各自用途，勿重复安装。";
    case Vdd::mismatch:return L"驱动与测试版本不符，请在设备管理器核对 26.12.3.103。";
    case Vdd::stopped:return L"VDD 未正常启动，请检查设备状态，保留系统安全设置。";
    case Vdd::ready:return L"VDD 26.12.3.103 已启动。按指南配置后在显示设置中启用扩展。";
    default:return L"未能核实 VDD，请在设备管理器检查显示适配器。";
    }
}
// No video writes or ownership signals. Skip the exclusive probe during sharing.
inline Bulk probeVideo(const Physical& unit,const State& s){
    if(unit.board!=Board::present || !unit.bound || s.paused || s.working ||
       s.picking || s.mirroring() || s.hid!=Hid::ready || s.quitting)return Bulk::unknown;
    auto path=videoPath();
    if(path.empty())return Bulk::missing;
    auto file=CreateFileW(path.c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_EXISTING,
                          FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OVERLAPPED,nullptr);
    if(file==INVALID_HANDLE_VALUE){
        auto e=GetLastError();
        return e==ERROR_SHARING_VIOLATION || e==ERROR_ACCESS_DENIED || e==ERROR_BUSY ?
            Bulk::busy:Bulk::error;
    }
    WINUSB_INTERFACE_HANDLE usb{};
    bool ok=WinUsb_Initialize(file,&usb)!=FALSE;
    if(ok)WinUsb_Free(usb);
    CloseHandle(file);
    return ok?Bulk::opened:Bulk::error;
}
inline wstring videoAdvice(const Physical& p,const State& s,Bulk probe){
    if(p.board==Board::absent)return L"未接到目标板。请用 USB 数据线直连一块 G32S107，核对固件及 USB 模式。";
    if(p.board!=Board::present){
        State status;status.board=p.board;
        return wstring(usbText(status))+L"。请核实单板后重新检测。";
    }
    wstring answer;
    if(s.paused)answer=L"请先关闭旧控制台，再点「恢复连接」。";
    else if(s.hid==Hid::manual)answer=L"未收到视频 AUTO 能力。请核对板端固件，关闭旧控制台后重新检测。";
    else if(s.hid!=Hid::ready)answer=wstring(hidText(s.hid))+L"。请检查 MI_01 和固件版本。";
    if(!p.winusb)return answer+L"\r\nMI_00 未正常绑定 WinUSB。请向板卡提供方获取匹配支持，勿替换复合父设备、HID 或音频驱动。";
    if(!p.bound || probe==Bulk::missing)return answer+L"\r\nMI_00 已绑定，但未找到唯一接口 GUID。请核对 SDK 描述符或配套 INF，详见本地指南。";
    if(!answer.empty())return answer;
    if(s.picking || s.mirroring())return L"正在选源或共享，已跳过独占测试。需要复查时先停止共享。";
    if(probe==Bulk::busy)return L"MI_00 被占用或访问被拒。关闭旧控制台、音乐助手或其他发送程序，再重新检测。";
    if(probe==Bulk::opened)return L"AUTO · MI_00 WinUSB、接口 GUID 和独占打开通过。请核对固件，再选择窗口或屏幕。";
    return L"未能打开 MI_00。请检查数据线、设备状态与权限，稍后重新检测。";
}
inline wstring localGuide() try {
    auto path=executable().parent_path()/L"README.md";
    auto size=std::filesystem::file_size(path);
    if(size && size<=128*1024){
        std::string bytes(size,0);
        if(std::ifstream(path,std::ios::binary).read(bytes.data(),size)){
            wstring text(size,0);
            int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,bytes.data(),int(size),text.data(),int(size));
            if(n>0){
                text.resize(n);
                wstring lines;
                for(auto ch:text)if(ch!='\r'){if(ch=='\n')lines+=L'\r';lines+=ch;}
                return lines;
            }
        }
    }
    return L"请从原版 ZIP 完整解压 README.md。";
}catch(...){return L"无法读取同目录 README.md，请重新完整解压 ZIP。";}

// Modeless so the Stop button remains accessible. Only the UI requests work
// and reads the result once the inventory thread has handed it back.
struct ConnectionHelp {
    Controls& c;
    HWND popup{},guide{};
    std::atomic<bool> pending{};
    wstring result;
    void inspect(){
        if(!pending)return;
        try{
            auto unit=physical();
            auto state=c.get();
            auto probe=probeVideo(unit,state);
            result=L"窗口与屏幕镜像  ·  无需 VDD\r\n"+videoAdvice(unit,state,probe)+
                L"\r\n\r\n手动扩展桌面  ·  实验性\r\n"+vddAdvice(inspectVdd())+
                L"\r\n停止共享后仍需手动断开虚拟屏。";
        }catch(...){result=L"未能完成检测，请查看本地指南后重试。";}
        pending=false;
    }
    void check(){
        c.rescan=true;
        SetDlgItemTextW(popup,HUB_HELP_TEXT,L"正在检测连接和可选驱动…");
        EnableWindow(GetDlgItem(popup,HUB_RECHECK),FALSE);
        pending=true;
        SetTimer(popup,1,100,nullptr);
    }
    static INT_PTR CALLBACK dialog(HWND w,UINT msg,WPARAM wp,LPARAM lp){
        auto self=reinterpret_cast<ConnectionHelp*>(GetWindowLongPtrW(w,DWLP_USER));
        if(msg==WM_INITDIALOG){
            SetWindowLongPtrW(w,DWLP_USER,lp);
            return TRUE;
        }
        if(!self)return FALSE;
        if(msg==WM_DESTROY){
            if(self->popup==w)self->popup=nullptr;
            if(self->guide==w)self->guide=nullptr;
        }
        if(msg==WM_CLOSE || (msg==WM_COMMAND && LOWORD(wp)==IDCANCEL)){
            DestroyWindow(w);return TRUE;
        }
        if(w!=self->popup)return FALSE;
        if(msg==WM_TIMER && wp==1 && !self->pending){
            KillTimer(w,1);
            SetDlgItemTextW(w,HUB_HELP_TEXT,self->result.c_str());
            EnableWindow(GetDlgItem(w,HUB_RECHECK),TRUE);
            return TRUE;
        }
        if(msg!=WM_COMMAND || HIWORD(wp)!=BN_CLICKED || !lp || HWND(lp)!=GetDlgItem(w,LOWORD(wp)))return FALSE;
        switch(LOWORD(wp)){
        case HUB_RECHECK:self->check();return TRUE;
        case HUB_GUIDE:self->show(GetWindow(w,GW_OWNER),true);return TRUE;
        case HUB_OFFICIAL:
            if(INT_PTR(ShellExecuteW(w,L"open",vddPage,nullptr,nullptr,SW_SHOWNORMAL))<=32)
                MessageBoxW(w,vddPage,L"请在浏览器中打开官方发布页",MB_ICONINFORMATION);
            return TRUE;
        }
        return FALSE;
    }
    void show(HWND parentWindow,bool local){
        HWND& w=local?guide:popup;
        if(!w)w=CreateDialogParamW(GetModuleHandleW(nullptr),
            MAKEINTRESOURCEW(local?HUB_GUIDE_DIALOG:HUB_CHECK_DIALOG),parentWindow,dialog,LPARAM(this));
        if(!w){MessageBoxW(parentWindow,L"请打开程序同目录的 README.md。",L"THE HUB",MB_ICONINFORMATION);return;}
        if(local)SetDlgItemTextW(w,HUB_HELP_TEXT,localGuide().c_str());
        else check();
        ShowWindow(w,SW_SHOWNORMAL);
        SetForegroundWindow(w);
    }
    bool route(MSG& m){
        return (popup && IsDialogMessageW(popup,&m)) || (guide && IsDialogMessageW(guide,&m));
    }
};
} // namespace hub

#pragma once
#include "capture.hpp"
#include "clock_worker.hpp"
#include <shobjidl.h>
#include <wtsapi32.h>
#pragma comment(lib,"wtsapi32")
namespace hub {
inline bool inputSession(){
    DWORD session=0;
    if(!ProcessIdToSessionId(GetCurrentProcessId(),&session) || session!=WTSGetActiveConsoleSessionId())return false;
    HDESK desk=OpenInputDesktop(0,FALSE,DESKTOP_READOBJECTS);
    if(!desk)return false;
    wchar_t name[64]{};
    DWORD n=0;
    bool usable=GetUserObjectInformationW(desk,UOI_NAME,name,sizeof(name),&n) && !_wcsicmp(name,L"Default");
    CloseDesktop(desk);
    return usable;
}
inline const wchar_t* stoppedText(EndReason reason){
    switch(reason){
    case EndReason::expired:return L"共享已中断，请重新选择。";
    case EndReason::closed:return L"来源已关闭或授权已撤销。请重新选择。";
    case EndReason::denied:return L"系统拒绝采集。可继续使用基础功能。";
    case EndReason::lost:return L"连接已中断或已交接。重新连接后请重新选择。";
    case EndReason::locked:return L"会话已变化，镜像已停止。请重新选择。";
    case EndReason::timeout:return L"8 秒内未收到首帧，已停止镜像。";
    case EndReason::busy:return L"视频接口忙，已停止镜像。";
    case EndReason::failed:return L"采集或传输失败，已停止镜像。请检查设备与来源。";
    default:return L"已停止共享。";
    }
}
inline wstring cleanupNotice(const Target& old){
    switch(old->progress.cleanup.load()){
    case Cleanup::pending:return L"上次共享 · 正在清理，面板状态未知。";
    case Cleanup::sent:return L"上次共享 · 清理指令已写入，面板待确认。";
    case Cleanup::deadline:return L"上次共享 · 清理超时，面板状态未知。";
    case Cleanup::writeFailed:return L"上次共享 · 写入失败，清理未完成，面板状态未知。";
    case Cleanup::incomplete:return L"上次共享 · 清理未完成，面板状态未知。";
    default:return {};
    }
}
inline Target selectedSource(Controls& c){
    std::lock_guard lock(c.guard);
    return c.selected;
}
inline void endSharing(Controls& c,const Target& old,EndReason reason){
    if(!old)return;
    old->cancel(reason);
    c.update([&](State& s){
        if(c.selected==old){
            c.retiring=old;
            if(old->progress.cleanup!=Cleanup::none)c.cleanupOwner=old;
            c.selected.reset();
            s.mirrorName.clear();
        }
        if(c.cleanupOwner.lock()==old)s.previousCleanup=cleanupNotice(old);
        if(!c.selected && c.retiring.lock()==old && !s.picking)
            s.mirrorStatus=stoppedText(old->reason.load());
    });
}
inline Target startSharing(Controls& c,wgc::GraphicsCaptureItem const& item){
    if(!item)return {};
    auto next=std::make_shared<Selection>();
    next->item=item;
    if(chartGuard.window){
        auto size=item.Size();
        if(!chartGuard.visible() || size.Width!=480 || size.Height!=854)return {};
        next->chartId=chartGuard.current();
        if(next->chartId!=101 && next->chartId!=202)return {};
    }
    wstring name=item.DisplayName().c_str();
    if(name.empty())throw E_INVALIDARG;
    Target result;
    next->link=c.generation;
    c.update([&](State& s){
        if(!s.mirrorReady() || c.ended() || c.paused() || c.servicing || c.selected)return;
        s.extensionHeld=true;s.mirrorName=name;s.mirrorStatus.clear();
        c.retiring.reset();
        result=c.selected=next;
    });
    return result;
}
// Only the explicit native extension route may open the private adapter.
template<class DesktopType> bool openSource(DesktopType& desk,Controls& c,const Target& target){
    if(!c.allowVideo || c.ended() || c.paused() || c.servicing || target!=selectedSource(c))return false;
    if(!target)return desk.open();
    desk.withdraw();
    return target->live() && target->link==c.generation;
}
// STA-owned operation. No async continuation captures the Tray or any HWND.
struct SourcePicker {
    winrt::Windows::Foundation::IAsyncOperation<wgc::GraphicsCaptureItem> op{nullptr};
    bool registered=false,confirming=false;
    unsigned epoch=0,link=0;
    void cancel(Controls& c,EndReason reason){
        ++epoch;
        if(op){try{op.Cancel();}catch(...){}op=nullptr;}
        endSharing(c,selectedSource(c),reason);
        c.update([&](State& s){
            if(s.picking)s.mirrorStatus=stoppedText(reason);
            s.picking=false;
        });
    }
    void status(Controls& c,const wchar_t* text){
        c.update([&](State& s){c.retiring.reset();s.picking=false;s.mirrorStatus=text;});
    }
    void choose(HWND win,Controls& c){
        if(confirming || op || !c.get().mirrorReady())return;
        bool switching=bool(selectedSource(c));
        cancel(c,EndReason::stopped); // switching ends the old grant even on cancellation
        if(c.shareEvent)c.shareEvent(switching?"switch-click":"choose-click",epoch);
        try{
            if(!registered || !inputSession() || !wgc::GraphicsCaptureSession::IsSupported())throw E_ACCESSDENIED;
            wgc::GraphicsCapturePicker picker;
            winrt::check_hresult(picker.as<IInitializeWithWindow>()->Initialize(win));
            link=c.generation;
            op=picker.PickSingleItemAsync();
            c.update([&](State& s){c.retiring.reset();s.picking=true;s.extensionHeld=true;s.mirrorStatus=L"请选择无敏感内容的窗口或屏幕。";});
        }catch(...){status(c,L"系统选择器不可用。请检查本地会话和采集权限。");}
    }
    void poll(HWND win,Controls& c){
        if(!op)return;
        if(link!=c.generation || !c.get().mirrorReady() || !inputSession()){cancel(c,EndReason::lost);return;}
        auto token=epoch;
        try{
            using Status=winrt::Windows::Foundation::AsyncStatus;
            if(op.Status()==Status::Started)return;
            auto done=std::exchange(op,nullptr);
            auto item=done.Status()==Status::Canceled?wgc::GraphicsCaptureItem{nullptr}:done.GetResults();
            if(!item){
                if(c.shareEvent)c.shareEvent("picker-cancel",epoch);
                status(c,L"已取消选择，未共享。");return;
            }
            wstring message=L"仅限无敏感测试内容。断线、强退或清理失败后，板上可能残留旧画面。"
                L"镜像不会增加桌面空间。确认开始共享以下来源？\n\n";
            if(chartGuard.window){
                auto size=item.Size();
                if(!chartGuard.visible() || size.Width!=480 || size.Height!=854){
                    status(c,L"仅允许 480×854 测试专屏，未共享。");return;
                }
                message+=L"请确认选中整块无通知的测试专屏，图案为 ";
                message+=chartGuard.current()==101?L"A 101。\n":L"B 202。\n";
            }
            message+=item.DisplayName().c_str();
            confirming=true;
            auto yes=MessageBoxW(win,message.c_str(),L"开始镜像",MB_YESNO|MB_DEFBUTTON2|MB_ICONWARNING);
            confirming=false;
            if(token!=epoch)return;
            if(yes!=IDYES){status(c,L"已拒绝共享，未开始采集。");return;}
            if(link!=c.generation || !inputSession() || !startSharing(c,item))throw E_ABORT;
            if(c.shareEvent)c.shareEvent("picker-confirm",epoch);
            c.update([](State& s){s.picking=false;});
        }catch(...){op=nullptr;status(c,L"选择失败或未获授权。未共享，请重新选择。");}
    }
};
} // namespace hub

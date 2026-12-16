#pragma once
#include "onboarding.hpp"
#include "wire.hpp"
#include <cfgmgr32.h>
#include <initguid.h>
#include <devpkey.h>
#pragma comment(lib,"cfgmgr32")
namespace hub {
inline bool same(const wstring& a,const wstring& b){return !_wcsicmp(a.c_str(),b.c_str());}
inline const wchar_t rootInstance[]=L"ROOT\\THEHUBDISPLAY\\0000";
struct DeviceList {
    HDEVINFO set;
    SP_DEVINFO_DATA d{sizeof(d)};
    explicit DeviceList(const wchar_t* which,DWORD flags=DIGCF_PRESENT):
        set(SetupDiGetClassDevsW(nullptr,which,nullptr,flags|DIGCF_ALLCLASSES)) {}
    ~DeviceList(){if(set!=INVALID_HANDLE_VALUE) SetupDiDestroyDeviceInfoList(set);}
    wstring prop(const DEVPROPKEY& key,bool multi=false) {
        wchar_t out[512]{};
        DEVPROPTYPE t{};
        DWORD n=0;
        if(!SetupDiGetDevicePropertyW(set,&d,&key,&t,(BYTE*)out,sizeof(out),&n,0) ||
           t!=DEVPROPTYPE(multi?DEVPROP_TYPE_STRING_LIST:DEVPROP_TYPE_STRING) ||
           n!=DWORD(2*(wcsnlen(out,512)+1+int(multi)))) return {};
        return out;
    }
    bool ok() {
        ULONG status=0,problem=0;
        return CM_Get_DevNode_Status(&status,&problem,d.DevInst,0)==CR_SUCCESS &&
               (status&DN_STARTED) && !(status&DN_HAS_PROBLEM);
    }
    template<class Visit> bool each(Visit visit){
        if(set==INVALID_HANDLE_VALUE) return false;
        for(DWORD i=0;;++i){
            if(!SetupDiEnumDeviceInfo(set,i,&d)) return GetLastError()==ERROR_NO_MORE_ITEMS;
            wchar_t id[MAX_DEVICE_ID_LEN]{};
            if(!SetupDiGetDeviceInstanceIdW(set,&d,id,MAX_DEVICE_ID_LEN,nullptr)) return false;
            CharUpperBuffW(id,DWORD(wcslen(id)));
            visit(wstring(id));
        }
    }
};
struct Physical {
    Board board{};
    bool hid=false, bound=false, all=false, winusb=false;
};
inline wstring videoPath() {
    constexpr GUID bulkId={0x8237b03f,0x1fdb,0x44bd,{0x82,0x22,0xd1,0xdb,0x08,0x7a,0x24,0x28}};
    return pathFor(bulkId,L"vid_a108&pid_ad13&mi_00");
}
inline Physical physical() {
    DeviceList list(L"USB");
    constexpr auto boardId=L"USB\\VID_A108&PID_AD13\\AD100";
    unsigned count=0,parts[5]{},good[5]{};
    bool serial=false;
    if(!list.each([&](const wstring& id){
        if(id.starts_with(L"USB\\VID_A108&PID_AD13\\")){++count;serial=(id==boardId);}
        for(int mi:{0,1,2,4}){
            if(!id.starts_with(L"USB\\VID_A108&PID_AD13&MI_0"+std::to_wstring(mi)+L"\\")) continue;
            ++parts[mi];
            auto svc=mi==0?L"WinUSB":mi==2?L"usbaudio":L"HidUsb";
            if(same(list.prop(DEVPKEY_Device_Parent),boardId) && same(list.prop(DEVPKEY_Device_Service),svc)
               && list.ok()) ++good[mi];
        }
    })) return {};
    if(!count) return {Board::absent};
    if(count!=1 || parts[1]>1 || parts[0]>1) return {Board::multiple};
    if(!serial) return {Board::wrong};
    bool bound=good[0]==1 && !videoPath().empty();
    return {Board::present,good[1]==1,bound,bound && good[1]==1 && good[2]==1 && good[4]==1 &&
        parts[2]==1 && parts[4]==1,good[0]==1};
}
struct Node {
    Adapter status=Adapter::unknown;
    wstring oem;
};
inline Node inspectRoot() {
    DeviceList roots(L"ROOT",0);
    Node result{Adapter::absent,{}};
    unsigned count=0;
    bool complete=roots.each([&](const wstring& id){
        if(!id.starts_with(L"ROOT\\THEHUBDISPLAY\\")) return;
        result.status=Adapter::conflict;
        if(++count>1 || id!=rootInstance || !same(roots.prop(DEVPKEY_Device_Class),L"Display") ||
           !same(roots.prop(DEVPKEY_Device_HardwareIds,true),L"ROOT\\THEHUBDISPLAY")) return;
        result.oem=roots.prop(DEVPKEY_Device_DriverInfPath);
        auto& o=result.oem;
        CharLowerBuffW(o.data(),DWORD(o.size()));
        if(o.size()<=7 || !o.starts_with(L"oem") || !o.ends_with(L".inf") ||
           o.find_first_not_of(L"0123456789",3)!=o.size()-4 ||
           #ifdef HUB_LAB_PACKAGE
           roots.prop(DEVPKEY_Device_DriverProvider)!=L"THE HUB Lab" ||
#else
           roots.prop(DEVPKEY_Device_DriverProvider)!=L"THE HUB" ||
#endif
           roots.prop(DEVPKEY_Device_DriverVersion)!=HUB_DISPLAY_TEXT) return;
        result.status=roots.ok()?Adapter::ready:Adapter::broken;
    });
    return complete ? result : Node{};
}
inline int activePaths() {
    UINT32 n=0,m=0;
    if(GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS,&n,&m)) return -1;
    std::vector<DISPLAYCONFIG_PATH_INFO> p(n);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(m);
    if(QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS,&n,p.data(),&m,modes.data(),nullptr)) return -1;
    int targets=0;
    for(unsigned i=0;i<n;i++){
        DISPLAYCONFIG_ADAPTER_NAME a{};
        a.header={DISPLAYCONFIG_DEVICE_INFO_GET_ADAPTER_NAME,sizeof(a),p[i].targetInfo.adapterId,0};
        if(DisplayConfigGetDeviceInfo(&a.header)) return -1;
        wstring path=a.adapterDevicePath;
        CharUpperBuffW(path.data(),DWORD(path.size()));
        if(path.starts_with(L"\\\\?\\ROOT#THEHUBDISPLAY#0000#")) ++targets;
    }
    return targets;
}
} // namespace hub

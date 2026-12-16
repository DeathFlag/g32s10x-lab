#pragma once
#include "inventory.hpp"
#include "release.hpp"
#include <softpub.h>
#include <wintrust.h>
#include <mscat.h>
#include <wincrypt.h>
#include <filesystem>
#include <stdexcept>
#include <memory>
#include <knownfolders.h>
#include <shlobj.h>
#include <versionhelpers.h>
#pragma comment(lib,"version")
#pragma comment(lib,"wintrust")
#pragma comment(lib,"crypt32")
#pragma comment(lib,"advapi32")
#pragma comment(lib,"shell32")
namespace hub {
using Path=std::filesystem::path;
inline Path executable(){
    wchar_t text[MAX_PATH]{};
    auto n=GetModuleFileNameW(nullptr,text,MAX_PATH);
    if(!n || n>=MAX_PATH) throw std::runtime_error("Executable path");
    return text;
}
inline bool platform(bool elevated) {
    SYSTEM_INFO sys{};
    GetNativeSystemInfo(&sys);
    OSVERSIONINFOEXW os{sizeof(os)};
    auto rtl=GetProcAddress(GetModuleHandleW(L"ntdll.dll"),"RtlGetVersion");
    using Version=LONG(WINAPI*)(OSVERSIONINFOW*);
    Version read{};
    memcpy(&read,&rtl,sizeof(read));
    return read && read((OSVERSIONINFOW*)&os)==0 && os.dwBuildNumber>=22000 &&
        os.wProductType==VER_NT_WORKSTATION && sys.wProcessorArchitecture==PROCESSOR_ARCHITECTURE_AMD64 &&
        sizeof(void*)==8 && (IsUserAnAdmin()!=FALSE)==elevated;
}
inline wstring hex(const BYTE* bytes,DWORD n){
    wstring s;
    for(DWORD i=0;i<n;i++){
        constexpr wchar_t digits[]=L"0123456789ABCDEF";
        s+=digits[bytes[i]>>4];s+=digits[bytes[i]&15];
    }
    return s;
}
struct Handles {
    std::vector<HANDLE> held;
    Handles()=default;
    Handles(const Handles&)=delete;
    ~Handles(){for(auto h:held) CloseHandle(h);}
    // Hold every directory against rename. File handles deny delete and write
    // through authorization and the device transaction. Accept local NT paths only.
    HANDLE pin(const Path& p,bool dir=false,bool parents=true,bool published=false,bool erase=false){
        if(!p.is_absolute() || p.native().size()>=MAX_PATH || p.root_name().native().size()!=2 ||
           GetDriveTypeW(p.root_path().c_str())!=DRIVE_FIXED ||
           p.native().find(L':',2)!=wstring::npos || p.lexically_normal()!=p)
            throw std::runtime_error("Path");
        if(parents && p.parent_path()!=p.root_path()) pin(p.parent_path(),true,true);
        HANDLE h=CreateFileW(p.c_str(),dir?FILE_READ_ATTRIBUTES:GENERIC_READ|(erase?DELETE:0),
            FILE_SHARE_READ|(dir?FILE_SHARE_WRITE:0),nullptr,OPEN_EXISTING,
            FILE_FLAG_OPEN_REPARSE_POINT|(dir?FILE_FLAG_BACKUP_SEMANTICS:0),nullptr);
        if(h==INVALID_HANDLE_VALUE) throw std::runtime_error("Open");
        held.push_back(h);
        BY_HANDLE_FILE_INFORMATION stat{};
        wchar_t target[512]{};
        auto n=GetFinalPathNameByHandleW(h,target,512,FILE_NAME_NORMALIZED);
        if(!n || n>=512 || !same(target,L"\\\\?\\"+p.native()) || !GetFileInformationByHandle(h,&stat) ||
           (stat.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT) ||
           !!(stat.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)!=dir || (!dir && !published && stat.nNumberOfLinks!=1))
            throw std::runtime_error("Redirect");
        return h;
    }
};
inline wstring hashFile(HANDLE file) {
    BCRYPT_ALG_HANDLE alg=nullptr;
    BCRYPT_HASH_HANDLE hash=nullptr;
    BYTE buffer[32768],out[32]{};
    DWORD count=0;
    bool ok=SetFilePointerEx(file,{},nullptr,FILE_BEGIN) &&
        !BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,nullptr,0) &&
        !BCryptCreateHash(alg,&hash,nullptr,0,nullptr,0,0);
    while(ok){
        ok=ReadFile(file,buffer,sizeof(buffer),&count,nullptr)!=0;
        if(!ok || !count) break;
        ok=!BCryptHashData(hash,buffer,count,0);
    }
    ok=ok && !BCryptFinishHash(hash,out,32,0);
    if(hash) BCryptDestroyHash(hash);
    if(alg) BCryptCloseAlgorithmProvider(alg,0);
    if(!ok || !SetFilePointerEx(file,{},nullptr,FILE_BEGIN)) throw std::runtime_error("SHA256");
    return hex(out,32);
}
inline bool currentVersionOf(const Path& p,DWORD high,DWORD low) {
    DWORD dummy=0;
    Bytes bytes(GetFileVersionInfoSizeW(p.c_str(),&dummy));
    VS_FIXEDFILEINFO* info=nullptr;
    UINT n=0;
    return !bytes.empty() && GetFileVersionInfoW(p.c_str(),0,DWORD(bytes.size()),bytes.data()) &&
        VerQueryValueW(bytes.data(),L"\\",(void**)&info,&n) && n>=sizeof(*info) &&
        info->dwFileVersionMS==high && info->dwFileVersionLS==low;
}
inline bool currentVersion(const Path& p) {
    return currentVersionOf(p,displayHigh,displayLow);
}
inline bool displayVersions(const std::array<Path,8>& paths) {
    return currentVersion(paths[0]) && currentVersion(paths[3]) &&
           currentVersion(paths[5]) && currentVersion(paths[7]);
}
inline bool signature(const Path& path,HANDLE file,const wchar_t* pin,
                      WINTRUST_CATALOG_INFO* catalog=nullptr){
    if(wcslen(pin)!=64) return false;
    GUID policy=WINTRUST_ACTION_GENERIC_VERIFY_V2;
    WINTRUST_FILE_INFO info{sizeof(info),path.c_str(),file,nullptr};
    WINTRUST_DATA data{};
    data.cbStruct=sizeof(data);
    data.dwUIChoice=WTD_UI_NONE;
    data.fdwRevocationChecks=WTD_REVOKE_WHOLECHAIN;
    data.dwProvFlags=WTD_REVOCATION_CHECK_CHAIN_EXCLUDE_ROOT | WTD_DISABLE_MD2_MD4;
    data.dwUnionChoice=catalog?WTD_CHOICE_CATALOG:WTD_CHOICE_FILE;
    if(catalog) data.pCatalog=catalog; else data.pFile=&info;
    data.dwStateAction=WTD_STATEACTION_VERIFY;
    bool ok=false;
    if(WinVerifyTrust((HWND)INVALID_HANDLE_VALUE,&policy,&data)==ERROR_SUCCESS){
        auto provider=WTHelperProvDataFromStateData(data.hWVTStateData);
        auto signer=provider?WTHelperGetProvSignerFromChain(provider,0,FALSE,0):nullptr;
        auto cert=signer && signer->csCertChain>1 ? WTHelperGetProvCertFromChain(signer,0):nullptr;
        BYTE buf[32]{};
        DWORD n=sizeof(buf);
        ok=cert && !cert->fTestCert && !cert->fSelfSigned && cert->pCert &&
            CertGetCertificateContextProperty(cert->pCert,CERT_SHA256_HASH_PROP_ID,buf,&n) &&
            n==32 && hex(buf,n)==pin;
    }
    data.dwStateAction=WTD_STATEACTION_CLOSE;
    WinVerifyTrust((HWND)INVALID_HANDLE_VALUE,&policy,&data);
    return ok;
}
inline bool member(const Path& cat,const Path& path,HANDLE file){
    HCATADMIN admin=nullptr;
    if(!CryptCATAdminAcquireContext2(&admin,nullptr,BCRYPT_SHA256_ALGORITHM,nullptr,0)) return false;
    BYTE digest[32]{};
    DWORD n=32;
    bool ok=false;
    if(SetFilePointerEx(file,{},nullptr,FILE_BEGIN) &&
       CryptCATAdminCalcHashFromFileHandle2(admin,file,&n,digest,0) && n==32){
        auto tag=hex(digest,n);
        WINTRUST_CATALOG_INFO c{};
        c.cbStruct=sizeof(c);
        c.pcwszCatalogFilePath=cat.c_str();
        c.pcwszMemberTag=tag.c_str();
        c.pcwszMemberFilePath=path.c_str();
        c.hMemberFile=file;
        c.pbCalculatedFileHash=digest;
        c.cbCalculatedFileHash=n;
        c.hCatAdmin=admin;
        ok=signature(path,file,release::microsoftCert,&c);
    }
    CryptCATAdminReleaseContext(admin,0);
    return ok;
}
struct Bundle {
    Path root;
    Handles files;
    explicit Bundle(Path base):root(base/L"Official"){}
    Package check(bool elevated=false) try {
        using namespace release;
#ifdef HUB_LAB_PACKAGE
        return Package::lab;
#endif
        auto source=discover(root.parent_path());
        if(source!=Package::checking) return source;
        Proof p{};
        p.platform=platform(elevated);
        auto paths=members(root);
        HANDLE h[8]{};
        p.complete=true;
        for(int i=0;i<8;i++) h[i]=files.pin(paths[i]);
        p.safePaths=true;
        p.release=*publisher && *projectCert && *microsoftCert && *driverCert &&
                  wcscmp(projectCert,microsoftCert)!=0;
        if(!p.release || !p.platform) return p.verdict();
        p.versions=displayVersions(paths);
        p.hashes=hashFile(h[1])==apply && hashFile(h[2])==store && hashFile(h[3])==node &&
            hashFile(h[4])==inf && hashFile(h[5])==dll && hashFile(h[6])==cat &&
            (elevated || hashFile(h[0])==installer);
        p.helper=signature(paths[0],h[0],projectCert) && signature(paths[3],h[3],projectCert);
        p.project=signature(paths[7],h[7],projectCert) &&
            signature(paths[1],h[1],projectCert) && signature(paths[2],h[2],projectCert);
        p.chain=signature(paths[5],h[5],driverCert);
        p.catalog=signature(paths[6],h[6],microsoftCert);
        p.inf=member(paths[6],paths[4],h[4]);
        p.dll=member(paths[6],paths[5],h[5]);
        return p.verdict();
    }catch(...){return Package::untrusted;}
};
} // namespace hub

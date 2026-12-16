// Layout tests read only files in the test extraction. All other boundaries use fakes.
#include <bcrypt.h>
#pragma comment(lib,"bcrypt")
static bool matchingFile(const std::filesystem::path& file){
    std::ifstream stream(file,std::ios::binary);
    std::vector<unsigned char> data{std::istreambuf_iterator<char>(stream),{}};
    unsigned char digest[32]{};
    assert(BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,data.data(),ULONG(data.size()),digest,32)==0);
    static constexpr wchar_t digits[]=L"0123456789ABCDEF";
    wstring actual;
    for(auto b:digest){actual+=digits[b>>4];actual+=digits[b&15];}
    return actual==musicHash;
}
static int layout(const std::filesystem::path& root,const wstring& kind){
    namespace fs=std::filesystem;
    auto file=root/L"HubDisplay.exe";
    auto helper=musicPath(file);
    assert(fs::is_regular_file(file));
    State s=basic();
    s.package=discover(root);
    assert(s.package==(kind==L"lab"?Package::lab:Package::absent));
    assert(!View{s}.item(Install).enabled && View{s}.item(Skip).enabled);
    s.skipped=true;
    Fake f;f.s=s;
    assert(operate(f,Action::install,true)==20 && !f.device && !f.uac);
    SimMusic io;
    io.missing=!fs::is_regular_file(helper);
    io.replaced=!io.missing && !matchingFile(helper);
    s.music=io.probe();
    assert(!io.starts && !io.changes);
    Clock c;int writes=0;
    c.tick({0,5},false,[&](Report p){++writes;return p==encode(5);});
    assert(c.ack(0,150,ack(5)) && writes==1);
    if(kind==L"full" || kind==L"restored"){
        assert(!io.missing && !io.replaced);
        musicClick("zip-start",s,io,MusicStart);
        assert(changeStartup(s.login,Startup::off,true));s.login=Startup::on;
        musicClick("zip-login",s,io,MusicLogin);
        assert(io.run==Startup::on && s.login==Startup::on && io.starts==1);
        auto resident=root/L"deployed"/L"HubDisplay.exe";
        auto origin=sourceForMusic(true,resident,file);
        assert(musicPath(origin)==helper && musicEntry(origin)==musicEntry(file));
        auto moved=root/L"moved"/file.filename();
        for(auto command:{musicEntry,loginCommand}){
            auto expected=command(origin);
            assert(classifyStartup({},expected,false)==Startup::off);
            assert(classifyStartup({},expected,true)==Startup::foreign);
            assert(classifyStartup(expected,command(moved),false)==Startup::foreign);
            assert(classifyStartup(command(resident),expected,false)==Startup::foreign);
            assert(classifyStartup(expected,expected,false)==Startup::on);
            assert(classifyStartup(L"\""+file.native()+L"\" --background",expected,false)==Startup::foreign);
            assert(classifyStartup(L"\""+file.native()+L"\" --music-login-old",expected,false)==Startup::foreign);
        }
        puts("RUN PASS both moved/stale/upgrade/shortcut=preserved original=owned");
        WindowState win;win.apply(UiCommand::quit);
        s=basic();s.music=io.probe();
        assert(!View{s}.item(MusicStart).enabled && io.starts==1 && io.run==Startup::on);
        musicClick("zip-stop-after-reopen",s,io,MusicStop);
        assert(!io.id && io.run==Startup::on);
        musicClick("zip-remove-login",s,io,MusicLogin);
        assert(io.run==Startup::off);
    }else{
        assert(s.music.status==(kind==L"replaced"?Music::conflict:Music::missing));
        assert(!View{s}.item(MusicStart).enabled && !io.starts && !io.changes);
    }
    printf("LAYOUT PASS %s helper=%s clock=1 ACK=1 UAC=0 install=0 starts=%u stops=%u writesRun=%u\n",
           utf8(kind).c_str(),utf8(helper.native()).c_str(),io.starts,io.stops,io.changes);
    return 0;
}

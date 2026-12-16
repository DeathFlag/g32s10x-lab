struct SimMusic {
    Startup run=Startup::off;
    Instance id{},launched{71,900};
    unsigned starts=0,stops=0,changes=0,waits=0;
    bool missing=false,replaced=false,collision=false,blocked=false,timeout=false,
         changed=false,denied=false,zeroExit=false,otherOwner=false,otherSession=false,
         wrongFolder=false,forgedWindow=false,closing=false;
    MusicState probe(){
        if(replaced || collision) return {Music::conflict,run};
        if(missing) return {Music::missing,run};
        if(!id) return {Music::idle,run};
        if(!verifiedInstance(id,id,!otherOwner,!otherSession,!wrongFolder,!forgedWindow))
            return {Music::conflict,run};
        return {Music::running,run,id};
    }
    bool change(Startup before,bool on){
        if(changed) run=Startup::foreign;
        if(denied || !changeStartup(before,run,on)) return false;
        ++changes;run=on?Startup::on:Startup::off;
        return true;
    }
    Instance start(){
        ++starts;
        if(blocked) return {};
        if(!zeroExit) id=launched;
        return launched;
    }
    bool close(Instance target){
        assert(id==target && probe().id==target);
        ++stops;closing=true;return true;
    }
    bool wait(Instance target,unsigned ms){
        assert(ms==100);
        ++waits;
        if(closing && !timeout){id={};closing=false;}
        return id!=target;
    }
};
static void musicLog(const char* name,const State& s,const SimMusic& io,Music before,int action){
    printf("MUSIC %s initial=%d action=%d calls(start/close/set/wait)=%u/%u/%u/%u login(center/music)=%d/%d pid=%u final=%d notice=%d text=%s/%s\n",
        name,int(before),action,io.starts,io.stops,io.changes,io.waits,int(s.login),int(s.music.login),
        io.id.pid,int(s.music.status),int(s.music.notice),utf8(musicText(s.music.status)).c_str(),
        utf8(musicTip(s.music)).c_str());
}
static void musicClick(const char* name,State& s,SimMusic& io,int id){
    auto previous=s.music.status;
    auto display=s.login;
    assert(View{s}.chooseMusic(id,s));
    assert(!View{s}.chooseMusic(id,s)); // No second queue slot or reentrant action
    if(id==MusicStart || id==MusicStop)
        assert(s.music.status==(id==MusicStart?Music::starting:Music::stopping));
    auto visible=View{s};
    assert(visible.item(Detail).enabled && visible.item(Copy).enabled && !visible.item(Install).enabled);
    assert(visible.item(Pause).enabled && visible.item(Retry).enabled && visible.item(Quit).enabled);
    s.music=manageMusic(io,s.music);
    assert(s.login==display);
    musicLog(name,s,io,previous,id);
}
static void musicCases(){
    State s=basic();SimMusic io;
    s.music=io.probe();
    assert(!io.starts && !io.changes && !View{s}.item(Install).enabled);
    View keys{s};
    for(int i=Install;i<End;++i){
        auto b=keys.item(i);
        if(b.visible && b.enabled) assert(keys.nextButton(keys.nextButton(i,false),true)==i);
    }
    assert(keys.nextButton(Quit,false)==MusicStart && keys.nextButton(MusicStart,false)==MusicLogin);
    puts("KEYS PASS Tab/Shift+Tab routes only visible enabled controls including music");
    render(L"music-idle.png",{s},1);
    musicClick("start",s,io,MusicStart);
    assert(s.music.status==Music::running && !View{s}.item(MusicStart).enabled && io.starts==1);
    musicClick("enable",s,io,MusicLogin);
    assert(io.run==Startup::on && io.id);
    s.clock=Sync::ok;
    render(L"music-running.png",{s},1.5);
    auto text=summary(s,L"");
    assert(text.find(L"71")==wstring::npos && text.find(L"已同步歌曲")==wstring::npos &&
           text.find(L"\\")==wstring::npos && text.find(L"曲目未核实")!=wstring::npos);
    musicClick("disable-while-running",s,io,MusicLogin);
    assert(io.run==Startup::off && io.id && !io.stops);
    musicClick("enable-again",s,io,MusicLogin);
    musicClick("stop",s,io,MusicStop);
    for(int i=0;i<10;i++){
        s.board=i%2?Board::absent:Board::present;
        s.music.refresh(io.probe());
    }
    assert(io.run==Startup::on && io.starts==1 && !io.id && io.stops==1);
    for(int combination=0;combination<4;++combination){
        for(int order=0;order<2;++order){
            s=basic();io={};s.music=io.probe();
            if(combination&1){
                assert(changeStartup(s.login,Startup::off,true));s.login=Startup::on;
            }
            if(combination&2) musicClick("opt-in",s,io,MusicLogin);
            assert(!io.id && !io.starts);
            WindowState w;
            int center=0;
            auto logon=[&](){
                MusicState launch;launch.job=MusicCommand::start;
                for(int j=0;j<2;j++){
                    if(j==order){
                        if(s.login==Startup::on){assert(!wakeExisting(center!=0,true));center=1;}
                    }else if(io.run==Startup::on) s.music=manageMusic(io,launch,true);
                }
            };
            logon();logon();
            assert(!w.visible && center==int(combination&1) && io.starts==unsigned(combination>>1));
            assert(bool(io.id)==bool(combination&2));
            printf("LOGIN mask=%d order=%d active=%d/%d repeated=1 quiet=1 starts=%u\n",
                combination,order,center,int(bool(io.id)),io.starts);
            w.apply(UiCommand::open);w.apply(UiCommand::hide);w.apply(UiCommand::open);
            assert(w.visible);w.apply(UiCommand::quit);
            assert(!io.stops && io.starts==unsigned(combination>>1));
        }
    }
    for(int i=0;i<7;++i){
        io={};io.id={42,808};
        if(!i) io.missing=true;
        if(i==1) io.wrongFolder=true;
        if(i==2) io.otherOwner=true;
        if(i==3) io.otherSession=true;
        if(i==4) io.forgedWindow=true;
        if(i==5) io.replaced=true;
        if(i==6) io.collision=true;
        s=basic();s.music=io.probe();
        assert(!View{s}.item(MusicStart).enabled && !View{s}.item(MusicStop).enabled && View{s}.item(Adjust).enabled);
        assert(s.music.status==(i?Music::conflict:Music::missing));
        if(i<2) render(i?L"music-conflict.png":L"music-missing.png",{s},i?1:0.81);
        const char* names[]={"missing","different-path","different-user","different-session","fake-window","bad-file","duplicate"};
        musicLog(names[i],s,io,Music::checking,0);
    }
    io={};io.id={42,500};s.music=io.probe();
    assert(!View{s}.item(MusicStart).enabled);
    musicLog("prestarted",s,io,Music::checking,0);
    assert(View{s}.chooseMusic(MusicStop,s));
    ++io.id.created;
    s.music=manageMusic(io,s.music);
    assert(!io.stops && s.music.notice==MusicNotice::changed);
    musicLog("pid-reused",s,io,Music::running,MusicStop);
    io.timeout=true;
    musicClick("timeout",s,io,MusicStop);
    assert(io.waits==40 && io.id && s.music.notice==MusicNotice::timeout);
    io.id={};s.music.refresh(io.probe());
    assert(s.music.status==Music::idle && !io.starts);
    musicLog("external-exit",s,io,Music::running,0);
    for(int i=0;i<2;i++){
        io={};s.music=io.probe();io.blocked=!i;io.zeroExit=i!=0;
        musicClick(i?"command-zero-no-process":"policy",s,io,MusicStart);
        assert(s.music.status==Music::failed && !io.id);
        for(int j=0;j<12;++j)s.music.refresh(io.probe());
        assert(io.starts==1);
    }
    render(L"music-failure.png",{s},1);
    io={};musicClick("explicit-retry",s,io,MusicStart);
    io.id={};auto gone=io.probe();gone.notice=MusicNotice::unexpected;s.music.refresh(gone);
    assert(io.starts==1 && s.music.notice==MusicNotice::unexpected);
    musicLog("crashed",s,io,Music::running,0);
    for(int i=0;i<2;i++){
        io={};s.music=io.probe();io.changed=!i;io.denied=i!=0;
        musicClick(i?"denied":"external-run-change",s,io,MusicLogin);
        assert(!io.changes && s.music.notice==MusicNotice::login);
    }
    io={};io.run=Startup::foreign;s.music=io.probe();
    assert(!View{s}.item(MusicLogin).enabled);
    MusicState launch;launch.job=MusicCommand::start;
    manageMusic(io,launch,true);assert(!io.starts);
    musicLog("old-run-or-shortcut",s,io,Music::checking,0);
    io={};s.music=io.probe();
    assert(View{s}.chooseMusic(MusicStart,s));io.replaced=true;
    s.music=manageMusic(io,s.music);assert(!io.starts && s.music.status==Music::conflict);
    musicLog("replaced-before-launch",s,io,Music::idle,MusicStart);
    printf("MUSIC PASS no automatic restarts or forced exits\n");
}

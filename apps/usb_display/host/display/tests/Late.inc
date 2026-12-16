// Park the consumer immediately before manageMusic. Time moves only at
// explicit hand-offs. The first read and all 50 later polls use Canvas' selector.
enum class Order { late, before, finishFirst, timeoutFirst, unknown, external, replacement, nextJob };
static void lateCase(MusicCommand cmd,bool tray,bool fail,Order order=Order::late){
    using Exit=State::Exit;
    Schedule q;
    auto& s=q.s;
    ExitIO io;
    bool start=cmd==MusicCommand::start,stop=cmd==MusicCommand::stop;
    bool enable=cmd==MusicCommand::enable,login=!start && !stop;
    int id=login?MusicLogin:start?MusicStart:MusicStop;
    io.run=enable?Startup::off:Startup::on;
    if(stop) io.id={200,42};
    io.blocked=fail && start;
    io.timeout=fail && stop;
    io.denied=fail && login;
    io.unreadable=order==Order::unknown;
    s.login=Startup::on;
    WindowState window;
    window.apply(UiCommand::open);
    int consumed=0;
    std::thread worker([&]{
        musicLoop(q,[&]{return q.now;},[&](MusicState request){
            if(request.job!=MusicCommand::none){++consumed;q.checkpoint();}
            return manageMusic(io,request);
        },[&]{return window.visible;});
    });
    q.arrive();
    View choice{s};
    assert(choice.musicAction(id)==cmd && choice.chooseMusic(id,s));
    if(tray) window.apply(UiCommand::hide);
    assert(q.now==1000 && View{s}.item(Quit).enabled && window.pollExit(s,q.now,true)==Exit::wait);
    q.step();
    assert(consumed==1 && s.music.job==cmd && !io.changes && !io.starts && !io.stops);
    q.now=6999;
    assert(window.pollExit(s,q.now,false)==Exit::wait && window.pollExit(s,q.now,true)==Exit::wait);
    assert(s.quitDeadline==7000 && !View{s}.item(Quit).enabled && !View{s}.item(Login).enabled);
    assert(View{s}.item(Detail).enabled && View{s}.item(Copy).enabled && !choice.chooseMusic(id,s));
    auto end=[&]{q.stop=true;q.advance.release();worker.join();};
    if(order==Order::before || order==Order::finishFirst){
        q.now=order==Order::before?6999:7000;
        q.step();
        assert(window.pollExit(s,q.now,false)==Exit::done && window.exiting && !s.quitTimedOut);
        assert(io.changes==1 && s.music.login==Startup::off);
        printf("BOUNDARY finish-first ms=%llu exit=done writes=1 login=off\n",q.now);
        end();
        return;
    }
    q.now=7000;
    assert(window.pollExit(s,q.now,false)==Exit::retry && window.visible && !window.exiting && !s.quitting);
    assert(!View{s}.item(id).enabled && !choice.chooseMusic(id,s));
    wstring pending=View{s}.musicMessage();
    assert(pending.find(L"尚未确认")!=wstring::npos && pending.find(L"重试")==wstring::npos);
    q.now=order==Order::timeoutFirst?7000:7200;
    q.step();
    Tick finished=q.now;
    bool error=fail || io.unreadable;
    assert(!s.quitTimedOut && s.musicFailure==error && s.music.job==MusicCommand::none);
    wstring actual=View{s}.musicMessage();
    auto expected=io.unreadable?L"音乐自启状态未知":
        fail?(login?L"登录项变更失败，请核对":start?L"无法启动或确认助手，请检查":L"退出超时，请查看原助手托盘"):
        start?L"音乐助手已启动":stop?L"助手已退出":enable?L"音乐助手登录自启已开启":L"音乐助手登录自启已关闭";
    assert(actual.starts_with(expected));
    for(int i=0;i<50;++i){
        q.step();
        assert(window.pollExit(s,q.now,false)==Exit::stay && window.visible && !window.exiting && !s.quitting);
        assert(View{s}.musicMessage()==actual);
    }
    assert(q.now==finished+5000 && consumed==1 && !q.stop);
    assert(io.changes==unsigned(login && !fail) && io.starts==unsigned(start) && io.stops==unsigned(stop));
    auto wanted=login && (enable==fail)?Startup::off:Startup::on;
    assert(io.run==wanted);
    assert(s.login==Startup::on && s.music.login==(io.unreadable?Startup::foreign:io.run));
    assert(s.music.id==io.id && bool(io.id)==((start && !fail) || (stop && fail)));
    assert(s.music.status==(io.id?Music::running:start && fail?Music::failed:Music::idle));
    assert(View{s}.item(MusicLogin).enabled==!io.unreadable && View{s}.item(MusicStop).enabled==bool(io.id));
    assert(View{s}.item(MusicStart).enabled==!io.id);
    window.apply(UiCommand::hide);
    assert(!window.visible && !window.exiting);
    window.apply(UiCommand::open);
    assert(View{s}.musicMessage()==actual);
    if(cmd==MusicCommand::disable && order==Order::late){
        if(tray) render(fail?L"late-denied-dpi.png":L"late-ok-small.png",{s},fail?1.5:0.81);
        else render(fail?L"late-denied.png":L"late-ok.png",{s},1);
    }
    printf("LATE-Q cmd=%d via=%s fail=%d order=%d accept=1000 wait=6999 cancel=7000 pending=%s first=%llu last=%llu polls=50 open=1 exit=0 consumed=%d start=%u close=%u writes=%u reads=%u center=%d login=%d pid=%u status=%s text=%s\n",
        int(cmd),tray?"tray":"window",fail,int(order),utf8(pending).c_str(),finished,q.now,consumed,io.starts,io.stops,
        io.changes,io.reads,int(s.login),int(s.music.login),io.id.pid,utf8(musicText(s.music.status)).c_str(),utf8(actual).c_str());
    if(order==Order::nextJob){
        assert(View{s}.chooseMusic(MusicLogin,s) && View{s}.musicMessage()!=actual);
        q.step();q.step();
        assert(consumed==2 && io.changes==2 && s.music.login==Startup::on && View{s}.musicMessage()!=actual);
    }
    if(order==Order::external || order==Order::replacement){
        if(order==Order::external) io.run=Startup::on;
        else ++io.id.created;
        for(int i=0;i<16;++i) q.step();
        assert(s.music.id==io.id && s.music.login==io.run && View{s}.musicMessage()!=actual && consumed==1);
    }
    if(error) assert(window.pollExit(s,q.now,true)==Exit::retry && !window.exiting);
    assert(window.pollExit(s,q.now,true)==Exit::done && window.exiting);
    printf("NEXT order=%d explicitExit=%d writes=%u login=%d created=%llu text=%s\n",
        int(order),error?2:1,io.changes,int(s.music.login),io.id.created,utf8(View{s}.musicMessage()).c_str());
    end();
}
static void lateCases(){
    for(auto cmd:{MusicCommand::start,MusicCommand::stop,MusicCommand::enable,MusicCommand::disable})
        for(bool tray:{false,true}) for(bool fail:{false,true}) lateCase(cmd,tray,fail);
    for(auto order:{Order::before,Order::finishFirst,Order::timeoutFirst,Order::unknown,Order::external,Order::nextJob})
        lateCase(MusicCommand::disable,false,false,order);
    lateCase(MusicCommand::start,true,false,Order::replacement);
    puts("LATE-Q PASS actions=16 additional=7");
}

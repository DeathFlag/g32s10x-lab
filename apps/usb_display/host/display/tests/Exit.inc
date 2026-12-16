#include <thread>
#include <semaphore>
#include <chrono>
// The test owns both sides. Park the production consumer after discovery,
// after taking the job, and after readback. Never sleep to win a race.
struct Schedule {
    State s=basic();
    std::binary_semaphore reached{0},advance{0};
    Tick now=1000;
    bool stop=false;
    unsigned polls=0;
    void checkpoint(){
        reached.release();
        assert(advance.try_acquire_for(std::chrono::seconds(8)));
    }
    void arrive(){assert(reached.try_acquire_for(std::chrono::seconds(8)));}
    void step(){advance.release();arrive();}
    State get(){return s;}
    template<class F> void update(F f){f(s);}
    bool ended(unsigned ms=0){
        if(ms){assert(ms==100);++polls;checkpoint();now+=100;}
        return stop;
    }
};
struct ExitIO : SimMusic {
    bool changedAfter=false,unreadable=false;
    unsigned reads=0;
    MusicState probe(){
        ++reads;
        auto value=SimMusic::probe();
        if(unreadable && changes) value.login=Startup::foreign;
        return value;
    }
    bool change(Startup old,bool enable){
        bool ok=SimMusic::change(old,enable);
        if(changedAfter) run=Startup::foreign;
        return ok;
    }
};
static void exitCases(){
    using Exit=State::Exit;
    Tick longest=0;
    for(auto action:{MusicCommand::enable,MusicCommand::disable,MusicCommand::start,MusicCommand::stop}){
        for(int timing=0;timing<8;++timing){
            Schedule q;
            auto& s=q.s;
            ExitIO io;
            bool login=action==MusicCommand::enable || action==MusicCommand::disable;
            bool start=action==MusicCommand::start;
            bool stop=action==MusicCommand::stop;
            if(action!=MusicCommand::enable) io.run=Startup::on;
            s.login=Startup::on;
            if(!start) io.id={42,808};
            auto id=login?MusicLogin:start?MusicStart:MusicStop;
            auto initial=io.probe();
            std::thread worker([&]{
                musicLoop(q,[&]{return q.now;},[&](MusicState request){
                    if(request.job!=MusicCommand::none) q.checkpoint();
                    auto done=manageMusic(io,request);
                    q.now+=io.waits*100;
                    return done;
                },[]{return true;});
            });
            q.arrive();
            View v{s};
            assert(v.musicAction(id)==action);
            WindowState window;window.apply(UiCommand::open);
            bool hide=timing==3, cancel=timing==4;
            if(hide || timing==1) window.apply(UiCommand::hide);
            Tick asked=q.now;
            auto quit=[&]{
                assert(View{s}.item(Quit).enabled);
                asked=q.now;
                auto decision=window.pollExit(s,asked,true);
                if(decision==Exit::wait){
                    assert(!View{s}.item(Login).enabled && !View{s}.item(Quit).enabled);
                    assert(!v.chooseMusic(id,s) && window.pollExit(s,asked+1,true)==Exit::wait);
                    assert(View{s}.item(Detail).enabled && View{s}.item(Copy).enabled);
                }
                return decision;
            };
            if(cancel){
                assert(quit()==Exit::done && !v.chooseMusic(id,s));
                assert(s.music.job==MusicCommand::none && !io.stops && !io.starts && !io.changes);
            }else{
                assert(v.chooseMusic(id,s) && !v.chooseMusic(id,s));
                if(!timing || timing==1 || timing>=5) assert(quit()==Exit::wait);
                if(timing==5){io.blocked=start;io.timeout=stop;io.denied=login;}
                if(timing==6){
                    if(login) io.changed=true;
                    else io.id={42,809};
                }
                if(timing==7 && login) io.changedAfter=true;
                assert(!io.starts && !io.stops && !io.changes);
                q.step();
                assert(q.polls==1 && s.music.job==action);
                if(timing==2) assert(quit()==Exit::wait);
                if(timing==7 && !login){
                    assert(window.pollExit(s,asked+5999,false)==Exit::wait);
                    assert(window.pollExit(s,asked+6000,false)==Exit::retry && !s.quitting && s.quitTimedOut);
                    assert(!View{s}.item(id).enabled);
                }
                q.step();
                assert(s.music.job==MusicCommand::none && q.polls==2 && io.reads>=3);
                if(hide){
                    assert(!window.visible && !window.exiting && !s.quitting);
                    window.apply(UiCommand::open);
                }
                auto decision=s.quitting?window.pollExit(s,q.now,false):quit();
                bool error=timing==5 || timing==6 || (timing==7 && login);
                longest=(std::max)(longest,q.now-asked);
                assert(decision==(error?Exit::retry:Exit::done));
                assert(window.exiting==!error && window.visible==error);
                assert(s.login==Startup::on && s.music.login==io.run);
                assert(io.starts==unsigned(start && timing!=6) && io.stops==unsigned(stop && timing!=6));
                assert(io.changes==unsigned(login && timing!=5 && timing!=6));
                if(error){
                    assert(!s.quitting && s.music.notice!=MusicNotice::none);
                    if(timing==5 && stop) assert(io.waits==40 && io.id);
                    if(timing>=6 && login) assert(io.run==Startup::foreign);
                    if(timing==6 && !login) assert(io.id.created==809);
                    if(timing==5) assert(View{s}.item(id).enabled);
                }else{
                    assert(bool(io.id)==!stop && io.run==(action==MusicCommand::disable?Startup::off:Startup::on));
                    SimMusic next;next.run=io.run;
                    MusicState request;request.job=MusicCommand::start;
                    manageMusic(next,request,true);manageMusic(next,request,true);
                    assert(next.starts==unsigned(io.run==Startup::on));
                }
            }
            printf("EXIT-Q action=%d timing=%d polls=%u start=%u close=%u runWrite=%u reads=%u login=%d/%d pid=%u exit=%d notice=%d waits=%u ms=%llu text=%s\n",
                int(action),timing,q.polls,io.starts,io.stops,io.changes,io.reads,int(s.login),int(io.run),io.id.pid,
                window.exiting,int(s.music.notice),io.waits,q.now-asked,utf8(musicTip(s.music)).c_str());
            q.stop=true;q.advance.release();worker.join();
        }
    }
    ExitIO deniedRead;
    deniedRead.unreadable=true;
    State uncertain=basic();uncertain.music=deniedRead.probe();
    assert(View{uncertain}.chooseMusic(MusicLogin,uncertain));
    assert(uncertain.exitDecision(0,true)==Exit::wait);
    uncertain.finishMusic(MusicCommand::enable,manageMusic(deniedRead,uncertain.music));
    assert(uncertain.exitDecision(200,false)==Exit::retry && deniedRead.changes==1 &&
           uncertain.music.notice==MusicNotice::login && !uncertain.quitting);
    puts("READBACK PASS Run write=1 read=unknown exit=cancelled no rollback");
    State normal=basic();normal.music={Music::running,Startup::on,{42,809}};
    WindowState w;
    assert(w.pollExit(normal,100,true)==Exit::done && w.exiting && normal.music.id.pid==42 &&
           normal.music.login==Startup::on && normal.music.job==MusicCommand::none);
    assert(longest==4100);
    printf("EXIT-Q PASS rows=32 longest_simulated_ms=%llu watchdog_ms=%llu\n",longest,State::quitLimit);
}

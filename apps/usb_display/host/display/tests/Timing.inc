static void timing(){
    for(Tick delay:{300,999,1000,1001,1500}){
        State s=basic();s.bulk=Bulk::missing;
        Clock c;
        int writes=0,requests=0;
        auto write=[&](Report){++writes;return true;};
        c.tick({1000,33365},false,write);
        assert(c.ack(0,1150,ack(5)));
        auto click=[&](Tick at){
            s.publishClock(c,at);
            bool enabled=View{s}.item(Adjust).enabled;
            assert(s.adjust()==enabled);
            requests+=enabled;
            assert(!s.adjust());
            printf("CLOCK t=+%llu enabled=%d accepted=%d writes=%d session=%u text=%s\n",
                at-1000,enabled,requests,writes,c.session,utf8(timeText(s)).c_str());
            if(enabled) assert(s.queued && timeText(s).find(L"同步")==wstring::npos);
            s.consume(c,at);
            c.tick({at,33365+int(at-1000)/1000},false,write);
            s.publishClock(c,at);
            return enabled;
        };
        assert(click(1000+delay)==(delay>=1000));
        if(delay<1000){
            assert(writes==1 && requests==0);
            assert(click(2500));
        }
        Tick sent=c.sent;
        assert(requests==1 && writes==2 && !s.adjust() && !c.ack(0,sent+10,ack(5)));
        assert(!c.ack(1,sent+11,ack(6)) && c.ack(0,sent+150,ack(6)) && !c.ack(0,sent+151,ack(6)));
        s.publishClock(c,sent+1000);
        assert(s.adjustable() && s.clock==Sync::ok);
        printf("CLOCK PASS click=%llu manual=1 writes=2 ACK1=5@150 ACK2=6@150 late/wrong-session/duplicate=0 final=%s\n",
               delay,utf8(timeText(s)).c_str());
    }
    for(bool fail:{true,false}){
        Clock c;State s=basic();int n=0;
        auto send=[&](Report){++n;return n==1 || !fail;};
        c.tick({0,5},false,send);
        assert(c.ack(0,150,ack(5)));
        c.request(300);c.tick({999,6},false,send);
        assert(n==1 && c.state==Sync::due);
        c.tick({1000,5},false,send);assert(n==1);
        for(int ms=1100;ms<=10000;ms+=100)c.tick({Tick(ms),5+ms/1000},false,send);
        s.publishClock(c,10000);
        assert(s.adjustable() && n==4 && !c.ack(0,10000,ack(13)));
        assert(s.clock==(fail?Sync::writeError:Sync::failed));
        printf("CLOCK PASS raced-throttle/same-second accepted=1 writes=%d lateAck=0 enabled=1 final=%s\n",n,utf8(timeText(s)).c_str());
    }
    for(auto h:{Hid::legacy,Hid::paused,Hid::unavailable}){
        State s=basic();Clock c;assert(s.adjust());
        s.hid=h;s.paused=h==Hid::paused;
        c.disconnect();s.publishClock(c,1100);
        assert(!s.queued && !s.adjustable() && !c.ack(0,1120,ack(5)));
        printf("CLOCK PASS interrupted=%d accepted=1 writes=0 oldAck=0 enabled=0 final=%s\n",int(h),utf8(timeText(s)).c_str());
    }
}

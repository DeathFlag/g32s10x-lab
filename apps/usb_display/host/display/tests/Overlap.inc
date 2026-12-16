static void overlapCases(){
    for(int mode=0;mode<10;++mode){
        const char* names[]={"daily-after-ack","change-while-pending","after-ack-control","pending-control",
                             "timezone-storm","day-change","write-error","resume","pause","console"};
        auto s=basic();s.bulk=Bulk::missing;
        Link link;auto& c=link.clock;
        std::vector<Tick> writes;
        int64_t local=7198;
        auto log=[&](const char* event,Tick ms,int match=-1){
            s.publishClock(c,ms);
            printf("OVERLAP %s %s ms=%llu civil=%lld session=%u queue=%d extra=%d writes=%zu sent=%llu token=%u ack=%d adjust=%d text=%s\n",
                names[mode],event,ms,local,c.session,s.queued || c.state==Sync::due,c.followup,writes.size(),
                c.sent,c.packet[5],match,View{s}.item(Adjust).enabled,utf8(timeText(s)).c_str());
        };
        auto tick=[&](Tick now,int64_t second,bool change){
            local=second;
            c.tick({now,local},change,[&](Report p){
                assert(writes.empty() || now-writes.back()>=1000);
                writes.push_back(now);
                assert(p==encode(local));
                return mode!=6 || now!=2000;
            });
            log(change?"change":"tick",now);
        };
        tick(1000,7198,false);
        assert(c.ack(0,1150,ack(58)));
        log("initial-ack",1150,1);
        s.publishClock(c,2000);
        assert(View{s}.item(Adjust).enabled && s.adjust() && !s.adjust());
        local=7199;log("manual",2000);
        s.consume(c,2000);
        tick(2000,7199,false);
        assert(writes.size()==2);
        if(mode==0 || mode==2){assert(c.ack(0,2150,ack(59)));log("manual-ack",2150,1);}
        if(mode>=7){
            if(mode==9){
                auto console=v3;console[4]=0x83;link.receive(0,2190,console);
                assert(link.hid==Hid::legacy && !link.ready(2190));
                s.hid=link.hid;
            }else{
                link.reset();s.paused=mode==8;s.hid=Hid::unavailable;
            }
            log("disconnect",2190);
            assert(!s.adjustable() && c.session==1);
            link.receive(1,2199,v3);assert(link.ready(2200));s.hid=link.hid;s.paused=false;
        }
        tick(2200,mode==0?7200:mode==5?86400:mode==2 || mode==3?7199:10800,mode==1 || mode>=4);
        assert(writes.size()==2 && c.sent==2000);
        if(mode==4) for(int k=1;k<=20;++k) tick(2200+k,10800+60*k,true);
        auto accepted=c.ack(0,2250,ack(59));
        log("original-ack",2250,accepted);
        assert(accepted==(mode==1 || mode==3 || mode==4 || mode==5));
        assert(!c.ack(0,2251,ack(59)));
        if(mode==2 || mode==3){assert(c.state==Sync::ok);continue;}
        assert(c.state!=Sync::ok && !s.adjustable());
        tick(2999,local,false);
        assert(writes.size()==2);
        if(mode==6){
            tick(3000,10801,false);assert(writes.size()==2);
            tick(4000,10802,false);
        }else tick(3000,local+1,false);
        assert(writes.size()==3 && !c.ack(0,c.sent+1,ack(59)));
        if(c.session) assert(!c.ack(0,c.sent+10,ack(c.packet[5])));
        assert(c.ack(c.session,c.sent+899,ack(c.packet[5])));
        log("fresh-ack",c.sent+899,1);
    }
    Clock c;
    int n=0;
    auto send=[&](Report){++n;return true;};
    c.tick({0,59},false,send);c.tick({200,7200},true,send);
    assert(!c.ack(0,900,ack(59)));
    c.tick({900,7200},false,send);c.tick({1999,7201},false,send);
    assert(n==1 && c.state==Sync::backoff);
    c.tick({2000,7201},false,send);
    assert(n==2 && c.attempt==2 && c.ack(0,2010,ack(1)));
    c.disconnect();c.tick({64999,7259},true,send);assert(n==2);
    c.tick({65000,7259},false,send);
    assert(n==3 && !c.ack(0,65010,ack(59)) && c.ack(1,65020,ack(59)));
    puts("OVERLAP PASS timeout origin=0 civil=59 change=200 ack@900=reject retry=2000 token=1 ACK=2010 session=1 token59@64999=blocked @65000=sent ack@65020=owned");
}

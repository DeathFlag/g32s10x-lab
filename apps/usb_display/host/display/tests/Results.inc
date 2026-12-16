// Feed observed PowerShell results to the real window policy and transaction.
struct RemovalCase : Transaction {
    bool failStop=false,failRun=false;
    int attempts=0;
    bool stop(){
        stopOK=!failStop;
        return Transaction::stop();
    }
    bool unregister(Startup was){
        ++attempts;
        if(failRun){calls+="unregister/";return false;}
        return Transaction::unregister(was);
    }
    int act(int word,Adapter nextAdapter){
        observed=nextAdapter;rc=word;checking=false;calls.clear();
        auto a=View{s}.maintenance(Remove);
        assert(a==Action::remove);
        Outcome observedStep;
        int result=operate(*this,a,true,&observedStep);
        s.complete(a,result,observedStep);
        auto note=summary(s,L"模拟发送端");
        assert(note.find(L"\\")==wstring::npos && note.find(L"oem")==wstring::npos);
        for(auto& ch:note) if(ch==L'\r' || ch==L'\n') ch=L' ';
        printf("DETAIL wire=0x%08X progress=%d raw=%d mapped=%d rc=%d calls=%s total(auth/device/stop/run/clean)=%d/%d/%d/%d/%d sender=%d login=%d file=%d text=%s summary=%s\n",
            word,int(observedStep.progress),observedStep.raw,observedStep.mapped,result,calls.c_str(),
            uac,device,stopped,attempts,cleaned,active,int(s.login),s.deployed,
            utf8(feedback(s)).c_str(),utf8(note).c_str());
        return result;
    }
};
static void removalCases(){
    std::ifstream input("results.txt");
    std::string stage,cause;
    int word,retry,repeat,bind,count=0;
    while(input>>stage>>cause>>word>>retry>>repeat>>bind){
        ++count;
        bool clear=cause=="0",special=cause=="22" || cause=="21";
        for(int mode=0;mode<(special?4:clear?3:1);++mode){
            RemovalCase t;
            t.s.login=Startup::on;t.s.adapter=Adapter::ready;t.s.deployed=true;
            t.failStop=special && (mode&1);
            t.failRun=special && (mode&2);
            if(clear && mode) t.fault=mode==1?"file-lock":"unknown";
            printf("INPUT step=%s cause=%s stopFail=%d runFail=%d fault=%s\n",
                stage.c_str(),cause.c_str(),t.failStop,t.failRun,t.fault.c_str());
            auto result=t.act(word,clear?Adapter::absent:Adapter::pending);
            auto r=t.s.removal;
            auto msg=feedback(t.s),detail=summary(t.s,L"");
            assert(t.uac==1 && t.device==1 && r.began() && t.stopped==1 && t.attempts==1 && t.s.heldAfterRemoval);
            assert(t.active==int(t.failStop) && t.s.login==(t.failRun?Startup::on:Startup::off));
            assert(r.stopFailed==t.failStop && r.runFailed==t.failRun && detail.find(msg)!=wstring::npos);
            if(special){
                int code=std::stoi(cause);
                bool node=stage=="node";
                auto expected=wstring(node?L"设备节点移除失败 ":L"设备删包失败 ")+std::to_wstring(code);
                assert(word==((node?0x46000000:0x42000000)|code));
                assert(result==code && r.raw==code && r.node==node && r.progress==Progress::started && !r.mapped);
                assert(!t.cleaned && t.s.deployed && msg.starts_with(expected));
                assert(msg.find(L"原可信套件")!=wstring::npos && msg.find(L"用户清理")==wstring::npos);
                assert(msg.find(L"已取消")==wstring::npos && detail.find(L"原码 "+std::to_wstring(code))!=wstring::npos);
                assert((msg.find(L"自启待查")!=wstring::npos)==t.failRun);
                assert((detail.find(L"停止成功")!=wstring::npos)==!t.failStop);
                assert((detail.find(L"自启已关")!=wstring::npos)==!t.failRun);
                assert((msg.find(L"停止失败")!=wstring::npos)==t.failStop);
                assert((detail.find(L"注销失败")!=wstring::npos)==t.failRun);
                if(code==21 && mode==3) render(node?L"node-21.png":L"package-21.png",{t.s,L"",true},node?0.81:1.5);
                if(code==22 && stage=="package" && mode==3) render(L"remove-device.png",{t.s,L"",true},0.81);
            }else if(clear){
                assert(!r.raw && result==(mode==1?22:mode==2?21:0));
                assert(msg.find(mode==1?L"用户清理":mode==2?L"设备复查":L"已完成")!=wstring::npos);
                if(stage=="package" && mode==1) render(L"remove-files.png",{t.s,L"",true},1.5);
            }else{
                assert(result && result!=1223 && t.s.deployed && !t.cleaned);
                if(cause=="1223") assert(r.raw==1223 && result==21 && msg.find(L"已取消")==wstring::npos);
                if(cause=="3010") assert(result==3010 && msg.find(L"重启")!=wstring::npos);
                if(cause=="throw"){
                    assert(word==0x45000015 && r.progress==Progress::uncertain && r.raw==21 && result==21);
                    assert(msg==L"设备复查未完成 21 · 原可信套件重试");
                    assert(detail.find(L"异常 21")!=wstring::npos && detail.find(L"原码 21")==wstring::npos);
                    if(stage=="node") render(L"node-throw.png",{t.s,L"",true},1);
                }else{
                    auto raw=std::stoll(cause);
                    assert(r.mapped==(raw<0 || raw>0xffffff) && r.raw==(r.mapped?21:raw));
                    if(r.mapped){
                        assert(result==21 && word==(stage=="node"?0x48000015:0x47000015));
                        assert(msg.starts_with(stage=="node"?L"设备节点移除失败":L"设备删包失败"));
                        assert(msg.find(L"原码见待办")!=wstring::npos && msg.find(L"21")==wstring::npos);
                        assert(detail.find(L"原码 21")==wstring::npos);
                    }
                }
            }
            t.failStop=t.failRun=false;t.fault.clear();
            t.s.adapter=clear?Adapter::absent:Adapter::pending;
            assert(retry==0x43000000 && repeat==retry && !bind);
            assert(!t.act(retry,Adapter::absent) && !t.act(repeat,Adapter::absent));
            assert(!t.s.deployed && t.s.login==Startup::off && !t.active);
            t.active=1;t.rc=bind;t.observed=Adapter::ready;
            assert(!t.click(Install) && t.s.deployed && t.s.adapter==Adapter::ready);
        }
    }
    assert(input.eof() && count==30);
    RemovalCase cancelled;
    cancelled.s.login=Startup::on;cancelled.s.deployed=cancelled.s.paused=true;
    assert(cancelled.act(1223,Adapter::ready)==1223 && !cancelled.device && !cancelled.stopped &&
           !cancelled.attempts && cancelled.s.login==Startup::on && feedback(cancelled.s).find(L"已取消")!=wstring::npos);
    puts("DETAIL PASS Store rows=30 provenance, refusal, recovery and rebind");
}

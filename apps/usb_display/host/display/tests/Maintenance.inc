// The production window selection and native transaction consume Store's actual
// wire result. All authorization, sender and user files are local to each case.
struct Transaction : Fake {
    std::string fault,calls;
    Adapter observed{};
    bool checking=false, helper=true, musicRun=true;
    State inspect(){
        if(checking && fault=="postthrow") throw 1;
        return s;
    }
    int authorize(bool removing){
        calls+="authorize/";
        ++uac;
        if(rc==1223 || rc==5) return rc;
        ++device;
        checking=true;
        s.adapter=fault=="unknown"?Adapter::unknown:observed;
        if(fault=="run-change") s.login=Startup::foreign;
        assert(removing==(rc!=0 && rc!=26));
        return rc;
    }
    bool stop(){
        calls+="stop/";
        if(fault=="timeout-run"){++stopped;throw 1;}
        if(fault=="replacement"){++stopped;return false;}
        return Fake::stop();
    }
    bool unregister(Startup expected){
        calls+="unregister/";
        if(fault=="timeout-run") throw 1;
        return Fake::unregister(expected);
    }
    bool clean(){
        calls+="clean/";
        return fault!="file-lock" && Fake::clean();
    }
    int click(int id,bool confirmed=true){
        auto a=View{s,L""}.maintenance(id);
        assert(a!=Action::none);
        checking=false;calls.clear();
        auto initial=describe(s);
        Outcome outcome;
        int result=operate(*this,a,confirmed,&outcome);
        s.complete(a,result,outcome);
        assert(helper && musicRun);
        printf("initial=%s calls=%s totals(uac/device/stop/unregister/clean)=%d/%d/%d/%d/%d sender=%d music=1 musicRun=1 raw=%d progress=%d rc=%d end=%s paused=%d text=%s/%s\n",
            utf8(initial).c_str(),calls.c_str(),uac,device,stopped,unregistered,cleaned,active,
            outcome.raw,int(outcome.progress),result,utf8(describe(s)).c_str(),int(s.paused),
            utf8(adapterText(s,L"")).c_str(),utf8(feedback(s)).c_str());
        return result;
    }
};
static void transactions(){
    Transaction t;
    for(int rc:{1223,5,13}){
        t=Transaction{};
        t.s.adapter=Adapter::ready;t.s.deployed=t.s.paused=true;t.s.login=Startup::on;
        t.rc=rc;t.before=rc!=13;
        assert(t.click(Remove)==rc && !t.stopped && !t.unregistered && t.active && t.s.paused && t.s.login==Startup::on);
    }
    std::ifstream f("steps.txt");
    std::string scenario,action,op,initial,after;
    int wire,adapter,n=0;
    while(f>>scenario>>action>>op>>wire>>adapter>>initial>>after){
        ++n;
        printf("MATRIX %s %s %s device(node/package/receipt/step/oem)=%s->%s wire=%d ",
            scenario.c_str(),action.c_str(),op.c_str(),initial.c_str(),after.c_str(),wire);
        if(action=="start" || action=="seed" || action=="reopen"){
            t=Transaction{};t.s.portable=true;t.s.deployed=scenario=="files";
        }
        if(action=="retry"){
            t.s.adapter=initial=="////"?Adapter::absent:Adapter::pending;
            if(t.s.login==Startup::foreign) t.s.login=Startup::off; // owner resolves the conflict
        }
        t.fault=action=="fault"?scenario:"";
        t.rc=wire;t.observed=Adapter(adapter);
        if(op=="Install"){
            t.active=1;
            int result=t.click(Install);
            assert(result==wire);
            if(result==26){
                assert(t.s.store==Store::residual && !t.stopped && !t.cleaned && !t.deploys);
                assert((!View{t.s}.item(Install).enabled && View{t.s}.item(Remove).enabled));
                if(action=="start"){
                    assert(t.click(Remove,false)==1223 && t.uac==1 && t.active);
                    t.rc=1223;
                    assert(t.click(Remove)==1223 && !t.stopped && !t.unregistered && t.active);
                }
            }else{
                assert(t.s.adapter==Adapter::ready && t.s.deployed);
                t.s.login=Startup::on;
            }
            continue;
        }
        int result=t.click(Remove);
        if(action=="refused"){
            assert(result==1 && !t.stopped && !t.unregistered && !t.cleaned && t.active);
        }else if(action=="fault" && scenario!="success"){
            int expected=scenario=="rc5"?5:scenario=="timeout3010"?3010:
                scenario=="timeout-run" || scenario=="run-change" || scenario=="replacement" || scenario=="file-lock"?22:21;
            assert(result==expected && t.s.deployed && !t.cleaned && t.s.heldAfterRemoval);
            assert(t.calls.starts_with("authorize/stop/unregister/"));
            assert(t.active==int(scenario=="replacement" || scenario=="timeout-run"));
            assert(t.s.login==(scenario=="timeout-run"?Startup::on:scenario=="run-change"?Startup::foreign:Startup::off));
            if(scenario=="unknown" || scenario=="postthrow")
                assert(t.s.removal.progress==Progress::uncertain && t.s.removal.raw==0);
            if(scenario=="child1223") assert(t.s.removal.raw==1223);
        }else{
            assert(!result && !t.s.deployed && !t.active && t.s.login==Startup::off && t.s.store==Store::cleared);
            assert(t.calls=="authorize/stop/unregister/clean/");
        }
    }
    assert(f.eof() && n==78);
    printf("MATRIX PASS observed device outputs=%d plus preflight refusals=3\n",n);
}

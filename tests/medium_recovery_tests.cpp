#include "medium_fixture.hpp"
static std::ofstream matrix;
static const char* label(State s){
    if(s==State::Sealed)return "sealed";
    if(s==State::OrphanedBound)return "orphan";
    return "ambiguous";
}
static void matrixTest(){
    matrix.open("matrix.csv");CHECK(matrix);
    matrix<<"operation,first,where,second,where2,result\n";
    unsigned total=0,nested=0,orphans=0;
    for(unsigned index=0;index<=5;++index){
        const bool history=index==5;
        auto s=cases[history?1:index];
        auto fresh=seed<3>(s.existing);
        if(history){
            s.name="replace_after_terminal";
            CHECK(run<3>(fresh,cases[4],7));
            fresh.events.clear();fresh.meter={};
        }
        auto complete=fresh;
        CHECK(run<3>(complete,s));
        auto& goal=complete.img.sd.files;
        CHECK(goal[mu::Original]==(s.action==A::DeletePhoto?"":"raw"));
        CHECK(goal[mu::Edit]==(s.cancel?"old":s.action==A::Put?"jpg":""));
        CHECK(goal[mu::OriginalDate]==(s.action==A::DeletePhoto?"":"date"));
        CHECK(goal[mu::EditDate]==(s.cancel?"stamp":""));
        if(s.cancel)CHECK(goal==fresh.img.sd.files);
        for(int n=mu::Count;n<3*mu::Count;n++)CHECK(goal[n].empty());
        CHECK(complete.meter.mb==2&&complete.meter.cp==2*(complete.meter.mb+complete.meter.mut));
        std::cout<<s.name<<" CP="<<complete.meter.cp<<" CAS="<<complete.meter.cas<<" MB="<<complete.meter.mb
                 <<" MUT="<<complete.meter.mut<<" slotReads="<<complete.meter.reads<<" cuts="<<complete.events.size()<<'\n';
        for(unsigned i=1;i<=complete.events.size();++i){
            auto broken=interrupt<3>(fresh,s,i);auto once=broken;
            auto status=checkRestart<3>(once,fresh.img,goal,3);
            ++total;if(status==State::OrphanedBound)++orphans;
            matrix<<s.name<<','<<i<<','<<complete.events[i-1]<<",0,none,"<<label(status)<<'\n';
            const auto& trace=once.events;
            for(unsigned j=1;j<=trace.size();++j){
                auto twice=broken;twice.cut=j;
                try{Disk<3> d(twice,3);d.boot();CHECK(false);}catch(Cut&){}
                twice.cut=0;
                auto result=checkRestart<3>(twice,fresh.img,goal,4);
                CHECK(result==status&&twice.img.sd==once.img.sd);
                CHECK(twice.img.nv.mb==once.img.nv.mb);
                matrix<<s.name<<','<<i<<','<<complete.events[i-1]<<','<<j<<','<<trace[j-1]<<','<<label(result)<<'\n';
                ++nested;
            }
        }
    }
    matrix.close();CHECK(matrix&&nested>total&&orphans>0);
    std::cout<<"first="<<total<<" nested="<<nested<<" orphans="<<orphans<<'\n';
}
static void extraTests();
int main(){
    std::cout<<std::unitbuf;
    test("Canonical 332-byte CP01 and every single-byte corruption",[]{
        Frame f;f.serial=1;f.key.medium[0]=1;f.key.source[0]=2;
        auto raw=encode(f);Frame out;CHECK(raw.size()==332&&decode(raw,out));
        for(size_t i=0;i<raw.size();++i){auto copy=raw;copy[i]^=1;CHECK(!decode(copy,out));}
        std::cout<<"Frame="<<sizeof(Frame)<<" Witness="<<sizeof(Witness)<<" Worker="<<sizeof(Worker<Disk<>>)
                 <<" Record="<<sizeof(Record)<<'\n';
    });
    test("Two keys lose a prior copy, three retain the witnessed pair",[]{
        auto a=interrupt<2>(seed<2>(false),cases[0],2);
        auto b=interrupt<3>(seed<3>(false),cases[0],2);
        Disk<2> x(a,3);Disk<3> y(b,3);
        CHECK(x.boot()==State::Ambiguous&&y.boot()==State::Sealed);
    });
    extraTests();
    test("Exhaustive modeled mutation and repeat recovery cuts",matrixTest);
}
static void blocked(Rig r){
    auto before=r.img;auto writes=r.meter.writes();
    Disk<> d(r,10);
    CHECK(d.boot()==State::Ambiguous&&r.img==before&&writes==r.meter.writes());
}
static unsigned findCut(const Rig& trace,const string& name){
    auto it=std::find(trace.events.begin(),trace.events.end(),name);
    CHECK(it!=trace.events.end());return unsigned(it-trace.events.begin()+1);
}
static void extraTests(){
    auto fresh=seed<3>(true),done=fresh;const auto op=cases[1];CHECK(run<3>(done,op));
    auto at=[&](string s){return interrupt<3>(fresh,op,findCut(done,s));};
    test("Reject replay, lost keys, changed neighbor, stale oracle and read errors",[&]{
        auto r=done;r.img.sd=fresh.img.sd;blocked(r);
        r=done;r.img.sd.slots[0]=at("mut2.after").img.sd.slots[0];blocked(r);
        r=done;r.img.nv=fresh.img.nv;blocked(r);
        r=done;r.img.oracle=fresh.img.oracle;blocked(r);
        r=done;r.loseWitness=true;blocked(r);
        r=done;r.badRead=true;blocked(r);
        r=done;r.img.sd.cid[1]++;blocked(r);
        r=done;r.img.sd.foreign=true;blocked(r);
        r=done;r.img.sd.files[mu::Original]="changed";blocked(r);
        for(unsigned i=0;i<2;++i){
            r=done;r.img.nv.keys[(r.img.oracle.serial-i)%3]={};blocked(r);
            r=done;r.img.nv.mb[i]={};blocked(r);
            r=done;r.img.sd.slots[i].resize(220);blocked(r);
        }
        r=done;r.img.nv.keys={};blocked(r);
        r=done;r.img.nv.mb={};blocked(r);
        r=done;r.img.sd.slots[0].clear();r.img.sd.slots[1].clear();blocked(r);
        r=done;r.img.nv.keys[r.img.oracle.serial%3][23]^=1;blocked(r);
        r=done;r.img.oracle.head[0]^=1;blocked(r);
        r=done;r.img.oracle.prior[1]^=1;blocked(r);
        r=done;r.img.nv.keys={};r.img.oracle={};Disk<> d(r,4);CHECK(!d.provision());
    });
    test("Pending is one exact target only; torn writes and foreign files block",[&]{
        auto r=at("mut2.after");r.img.sd.slots[1].clear();blocked(r);
        r=at("mut2.after");r.img.sd.slots[0].resize(17);blocked(r);
        r=at("mut2.after");r.img.sd.files[mu::staged(mu::Edit)]="bad";blocked(r);
        r=at("mut2.after");r.img.sd.owner="foreign";blocked(r);
        r=at("mut1.before");r.img.nv.mb[1][0]^=1;blocked(r);
        r=at("move.after");r.img.sd.files[mu::backup(mu::Edit)].clear();blocked(r);
        r=at("release.after");r.img.sd.files[mu::Meta]="bad";blocked(r);
        r=at("release.before");r.img.nv.mb[0][7]^=1;blocked(r);
        r=at("mut4.after");r.img.sd.files[mu::Edit]="bad";blocked(r);
    });
    test("Torn candidate never displaces the two witnessed keys",[]{
        auto base=seed<3>(true);
        auto r=interrupt<3>(base,cases[1],2);
        r.img.nv.keys[(r.img.oracle.serial+1)%3][80]^=1;
        Disk<> d(r,3);CHECK(d.boot()==State::Sealed);
        CHECK(r.img.sd==base.img.sd&&r.img.oracle==base.img.oracle);
        CHECK(run<3>(r,cases[2],4));
    });
    test("No repeated release after lost ACK; classify BIND and orphan",[&]{
        auto r=at("release.after");Disk<> d(r,3);
        CHECK(d.boot()==State::Sealed&&d.seen==State::ReleasePending);
        CHECK(!r.meter.mb&&!r.meter.mut&&!r.meter.tree&&r.img.nv.mb==done.img.nv.mb);
        r=at("release.before");Disk<> e(r,3);
        CHECK(e.boot()==State::Sealed&&e.seen==State::ReleasePending&&r.meter.mb==1);
        r=at("bind.before");Disk<> f(r,3);
        CHECK(f.boot()==State::Sealed&&f.seen==State::BoundPending);
        CHECK(r.img.sd==fresh.img.sd&&r.img.nv.mb==fresh.img.nv.mb);
        r=at("bind.after");auto before=r.img;Disk<> g(r,3);
        CHECK(g.boot()==State::OrphanedBound&&r.img==before&&!r.meter.writes());
    });
    test("Resource refusal, ambiguous CAS acknowledgement and detach at every CAS",[&]{
        auto r=fresh;r.noSpace=true;CHECK(!run<3>(r,op)&&r.img==fresh.img);
        r=fresh;r.lostAck=true;CHECK(!run<3>(r,op)&&!r.meter.mb&&!r.meter.mut);
        r.lostAck=false;Disk<> d(r,3);CHECK(d.boot()==State::Sealed);
        for(unsigned i=1;i<=done.meter.cas;++i){
            r=fresh;r.swapAt=i;CHECK(!run<3>(r,op));CHECK(r.meter.cas==i);
            blocked(r);
        }
        Rig unprovisioned;unprovisioned.substitute=true;Disk<> v(unprovisioned,1);
        CHECK(!v.provision());blocked(unprovisioned);
    });
    test("Fresh worker rejects old session, then accepts another operation",[&]{
        Rig r=fresh;Disk<> a(r,2);mu::Core<Disk<>> core(a);mu::Key key;mu::Plan p;
        CHECK(core.inspect(31,key)==C::Ok);
        CHECK(core.prepare(key,A::Put,{3,hashOf("jpg")},{},p)==C::Ok);
        a.revoked=true;Disk<> b(r,3);CHECK(b.boot()==State::Sealed);
        auto before=r.img;mu::Core<Disk<>> x(b);
        CHECK(x.chunk(p,false,0,"jpg")!=C::Ok&&x.commit(p,true)!=C::Ok&&r.img==before);
        CHECK(run<3>(r,op,4));CHECK(run<3>(r,cases[2],5));CHECK(run<3>(r,cases[3],6));
        CHECK(r.img.sd.files==Files{});
    });
    test("Counter and transition fences even with canonical CRC",[&]{
        auto r=at("mut2.before");Frame p,a;auto n=r.img.oracle.serial;
        CHECK(decode(r.img.nv.keys[n%3],p)&&decode(r.img.nv.keys[(n-1)%3],a));
        CHECK(pendingFrom(a,p));Frame q=p;
        q.next=P::Done;CHECK(!pendingFrom(a,q));
        q=p;q.key.number++;CHECK(!pendingFrom(a,q));
        q=p;q.target^=1;CHECK(!pendingFrom(a,q));
        q=p;q.slots[1][0]^=1;CHECK(!pendingFrom(a,q));
        q=p;q.serial=0;Frame b=a;b.serial=UINT64_MAX;CHECK(!pendingFrom(b,q));
        b=a;b.seq=UINT64_MAX;q=p;q.seq=b.seq;CHECK(!pendingFrom(b,q));
        b=a;b.phase=P::Applying;b.generation=UINT64_MAX;q=p;
        q.phase=P::Applying;q.generation=b.generation;q.next=P::Committed;CHECK(!pendingFrom(b,q));
        q=p;q.key.firstSeq++;auto raw=encode(q);Frame decoded;
        CHECK(decode(raw,decoded)&&!pendingFrom(a,decoded));
        r.img.nv.keys[n%3]=raw;
        Disk<> d(r,4);CHECK(d.sha(raw.data(),raw.size(),r.img.oracle.head));
        blocked(r);
    });
}

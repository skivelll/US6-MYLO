#include "medium_orphan_model.hpp"
#include "mylo/photo_service.hpp"
using namespace orphan_lab;
using Service=mu::PhotoService<CapturingDisk>;

struct Case {
    Rig r;
    std::optional<Archive> saved;
    mu::Plan p;
    void stop(Scenario s,unsigned cut){
        r.cut=cut;
        CapturingDisk d(r,saved);Service service(d);
        CHECK(service.start()==C::Ok);
        mu::Key k;CHECK(service.inspect(31,k)==C::Ok);
        auto data=s.action==A::Put?mu::Fact{3,hashOf("jpg")}:mu::Fact{};
        try{
            CHECK(service.plan(7,k,s.action,data,{},p)==C::Ok);
            if(s.action==A::Put)CHECK(service.upload(7,p,false,0,"jpg")==C::Ok);
            service.finish(7,p,!s.cancel);
            CHECK(false);
        }catch(Cut&){}
        r.cut=0;
    }
};

static bool blocked(const std::optional<Archive>& a,const Image& i){
    Vault v(a,i);
    return v.service(1,true,[]{CHECK(false);})==Outcome::Blocked&&v.current()==i&&v.preserved();
}

int main(){
    std::ofstream csv("service.csv");
    csv<<"scenario,cut,event,previous,repeat_cuts\n";
    unsigned total=0,repeated=0;
    auto idle=[]{};
    test("Verified backup before bind, service cuts and a genuinely new operation",[&]{
        for(bool history:{false,true})for(const auto& s:cases){
            if(history&&!s.existing)continue;
            auto base=seed<3>(s.existing);
            if(history){CHECK(run<3>(base,cases[1],1));base.events.clear();base.meter={};}
            for(unsigned cut=6;cut<=15;cut++){
                Case x{base,{},{}};
                x.stop(s,cut);
                CHECK(x.saved&&x.saved->before==base.img);
                const auto& crash=x.r.img;
                CHECK(blocked({},crash));
                Rig ordinary;ordinary.img=crash;
                Disk<3> d(ordinary,3);
                CHECK(d.boot()==State::OrphanedBound&&ordinary.img==crash&&!ordinary.meter.writes());
                CHECK(matches(*x.saved,crash));
                Vault v(x.saved,crash);
                CHECK(v.service(1,false,idle)==Outcome::Blocked&&v.current()==crash);
                CHECK(v.service(2,true,idle)==Outcome::Blocked&&v.current()==crash);
                unsigned steps=0;
                CHECK(v.service(1,true,[&]{++steps;})==Outcome::Switched);
                CHECK(v.epoch()==2&&v.current()==base.img&&v.preserved());
                CHECK(v.service(1,true,[]{CHECK(false);})==Outcome::Already);
                for(unsigned n=1;n<=steps;n++){
                    Vault again(x.saved,crash);unsigned count=0;
                    try{again.service(1,true,[&]{if(++count==n)throw Cut{};});CHECK(false);}catch(Cut&){}
                    CHECK(again.preserved()&&again.current()==(n==steps?base.img:crash));
                    Vault restart=again;
                    CHECK(restart.service(1,true,idle)==(n==steps?Outcome::Already:Outcome::Switched));
                    CHECK(restart.current()==base.img&&restart.epoch()==2&&restart.preserved());
                    ++repeated;
                }
                Rig fresh;fresh.img=v.current();
                Disk<3> remount(fresh,5);mu::PhotoService<Disk<3>> next(remount);
                CHECK(next.start()==C::Ok&&next.finish(7,x.p,true)==C::Forbidden);
                CHECK(run<3>(fresh,cases[1],6));
                CHECK(fresh.img.sd.files[mu::Original]==base.img.sd.files[mu::Original]);
                csv<<s.name<<','<<cut<<','<<x.r.events.at(cut-1)<<','<<history<<','<<steps<<'\n';
                ++total;
            }
        }
        csv.close();CHECK(csv&&total==90&&repeated==720);
    });
    test("Refuse damaged, foreign or stale evidence and any missing trust",[&]{
        Case x{seed<3>(true),{},{}};x.stop(cases[2],12);
        auto crash=x.r.img;
        for(int i=0;i<9;i++){
            auto bad=crash;
            if(i==0)bad.sd.cid[0]++;
            if(i==1)bad.sd.files[mu::Original]="other";
            if(i==2)bad.sd.files[mu::staged(mu::Edit)]="scratch";
            if(i==3)bad.sd.slots[0]="old";
            if(i==4)bad.nv.mb[1][44]^=1;
            if(i==5)bad.oracle.serial++;
            if(i==6)bad.nv.keys[1][13]^=1;
            if(i==7)bad.sd.foreign=true;
            if(i==8)bad.sd.files[mu::Edit]="new";
            CHECK(blocked(x.saved,bad));
        }
        auto old=*x.saved;old.epoch++;CHECK(blocked(old,crash));
        old=*x.saved;old.first[0]^=1;CHECK(blocked(old,crash));
        old=*x.saved;old.before.oracle.serial++;CHECK(blocked(old,crash));
        old=*x.saved;old.epoch=UINT64_MAX;Vault exhausted(old,crash,UINT64_MAX);
        CHECK(exhausted.service(UINT64_MAX,true,idle)==Outcome::Blocked);
        Vault denied(x.saved,crash);denied.authority=false;
        CHECK(denied.service(1,true,idle)==Outcome::Blocked);
        Vault damaged(x.saved,crash);unsigned n=0;
        CHECK(damaged.service(1,true,[&]{if(++n==7)damaged.damageSpare();})==Outcome::Blocked);
        CHECK(damaged.current()==crash);
        for(unsigned pos=1;pos<=8;pos++){
            Vault v(x.saved,crash);unsigned count=0;
            CHECK(v.service(1,true,[&]{if(++count==pos)v.exclusive=false;})==
                (pos==8?Outcome::Uncertain:Outcome::Blocked));
            CHECK(v.preserved()&&v.epoch()==(pos==8?2u:1u));
        }
        for(unsigned cut:{5u,16u}){
            Case y{seed<3>(true),{},{}};y.stop(cases[2],cut);
            CHECK(blocked(y.saved,y.r.img));
        }
    });
    std::cout<<"orphan="<<total<<" service_interruptions="<<repeated<<'\n';
}

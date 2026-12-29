#include "medium_fixture.hpp"
#include "mylo/photo_service.hpp"
#include "mylo/photo_reservation.hpp"

using Service=mu::PhotoService<Disk<3>>;
static void exercise(Rig& r,const Scenario& s){
    Disk<3> d(r,2);Service svc(d);
    mu::Key k;mu::Plan p;
    CHECK(svc.inspect(31,k)==C::Recovery);
    CHECK(svc.start()==C::Ok&&svc.inspect(31,k)==C::Ok);
    auto payload=s.action==A::Put?mu::Fact{3,hashOf("jpg")}:mu::Fact{};
    CHECK(svc.plan(0,k,s.action,payload,{},p)==C::Forbidden);
    CHECK(svc.plan(7,k,s.action,payload,{},p)==C::Ok);
    CHECK(p.jpegs==unsigned(s.existing)+(s.action==A::DeletePhoto));
    CHECK(p.sidecars==(s.existing?2u:0u)+(s.action==A::DeletePhoto));
    CHECK(svc.finish(8,p,true)==C::Forbidden);
    auto fake=p;++fake.jpegs;CHECK(svc.finish(7,fake,true)==C::Mismatch);
    if(s.action==A::Put){
        CHECK(svc.upload(8,p,false,0,"jpg")==C::Forbidden);
        CHECK(svc.upload(7,p,false,0,"jpg")==C::Ok);
    }
    CHECK(svc.finish(7,p,!s.cancel)==C::Ok);
    auto end=r.img;auto writes=r.meter.writes();
    CHECK(svc.finish(7,p,!s.cancel)==C::Ok&&svc.finish(7,p,s.cancel)==C::TooLate);
    CHECK(end==r.img&&writes==r.meter.writes());
    Disk<3> next(r,3);Service other(next);
    CHECK(other.start()==C::Ok&&other.finish(7,p,true)==C::Forbidden);
}
int main(){
    std::ofstream matrix("service-cuts.csv");
    matrix<<"operation,cut,event,outcome,repeat_cuts\n";

    test("Number reservation includes sidecars and interrupted writes",[]{
        for(const char* name:{"MYLO_000031.JPG","mylo_000031.jpg.tmp","MyLo_000031_EDIT_0001.JPG",
            "MYLO_000031.M02","MYLO_000031.JPG.date"})CHECK(mylo::reserved_number(name)==31);
        for(const char* name:{"","MYLO_0000311.JPG","MYLO_00003Z.JPG","XMYLO_000031.JPG"})
            CHECK(!mylo::reserved_number(name));
        CHECK(mylo::reserved_number("MYLO_999999.TXN")==999999);
    });
    for(auto s:cases)test(s.name,[s,&matrix]{
        auto initial=seed<3>(s.existing),goal=initial,r=initial;
        CHECK(run<3>(goal,s));exercise(r,s);
        CHECK(r.img.sd.files==goal.img.sd.files);
        if(s.action!=A::DeletePhoto)CHECK(hashOf(r.img.sd.files[mu::Original])==hashOf("raw"));
        const auto count=r.events.size();
        for(size_t i=1;i<=count;++i){
            auto stopped=initial;stopped.cut=i;
            try{exercise(stopped,s);CHECK(false);}catch(Cut&){}
            stopped.cut=0;stopped.events.clear();
            auto oracle=stopped;
            const auto verdict=checkRestart<3>(oracle,initial.img,goal.img.sd.files,4);
            const auto expected=verdict==State::Sealed?C::Ok:C::Recovery;
            auto once=stopped;
            Disk<3> disk(once,4);Service restart(disk);
            CHECK(restart.start()==expected&&once.img==oracle.img);
            const auto repeats=once.events.size();
            for(size_t j=1;j<=repeats;++j){
                auto twice=stopped;twice.cut=j;
                try{Disk<3> next(twice,4);Service again(next);again.start();CHECK(false);}catch(Cut&){}
                twice.cut=0;
                Disk<3> last(twice,5);Service finalBoot(last);
                CHECK(finalBoot.start()==expected&&twice.img.sd==once.img.sd);
                CHECK(twice.img.nv.mb==once.img.nv.mb);
            }
            matrix<<s.name<<','<<i<<','<<r.events.at(i-1)<<','
                  <<(expected==C::Ok?"sealed":"orphan")<<','<<repeats<<'\n';

        }
        std::cout<<"cuts "<<count<<"\n";
    });
    matrix.close();CHECK(matrix);
    test("No witness, orphan staging or unknown files never authorize writes",[]{
        for(bool foreign:{false,true}){
            auto r=seed<3>(true);
            r.loseWitness=!foreign;r.img.sd.foreign=foreign;
            auto before=r.img;Disk<3> d(r,2);Service svc(d);
            CHECK(svc.start()==C::Recovery&&before==r.img);
            mu::Key k;CHECK(svc.inspect(31,k)==C::Recovery);
        }
    });
    test("Corrupt upload is retired and does not block a new operation",[]{
        auto r=seed<3>(true);auto old=r.img.sd.files;Disk<3> d(r,2);Service svc(d);
        mu::Key k;mu::Plan p;
        CHECK(svc.start()==C::Ok&&svc.inspect(31,k)==C::Ok);
        CHECK(svc.plan(7,k,A::Put,{3,hashOf("jpg")},{},p)==C::Ok);
        CHECK(svc.upload(7,p,false,0,"bad")==C::BadHash&&r.img.sd.files==old);
        CHECK(svc.finish(7,p,true)==C::TooLate);
        CHECK(svc.inspect(31,k)==C::Ok&&svc.plan(8,k,A::DeletePhoto,{},{},p)==C::Ok);
        CHECK(svc.finish(8,p,false)==C::Ok&&r.img.sd.files==old);
    });
    test("Expiry releases binding, stale revision and changed mount refuse writes",[]{
        auto r=seed<3>(true);Disk<3> d(r,2);Service svc(d);
        mu::Key k;mu::Plan p;
        CHECK(svc.start()==C::Ok&&svc.inspect(31,k)==C::Ok);
        auto stale=k;stale.revision=hashOf("stale");
        CHECK(svc.plan(7,stale,A::DeletePhoto,{},{},p)==C::Stale);
        CHECK(svc.plan(7,k,A::Put,{3,hashOf("jpg")},{},p)==C::Ok);
        CHECK(svc.upload(7,p,false,0,"j")==C::Ok);
        d.now=120;CHECK(svc.poll()==C::Expired);
        CHECK(svc.finish(7,p,true)==C::TooLate);
        CHECK(svc.inspect(31,k)==C::Ok&&svc.plan(7,k,A::DeleteEdit,{},{},p)==C::Ok);
        auto before=r.img;d.mount="changed";
        CHECK(svc.finish(7,p,true)==C::WrongCard&&r.img==before);
    });
}

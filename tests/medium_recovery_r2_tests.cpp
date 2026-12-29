#include "medium_fixture.hpp"
static void stop(Rig r){
    const auto old=r.img;const auto n=r.meter.writes();
    Disk<> disk(r,28);
    CHECK(disk.boot()==State::Ambiguous&&r.img==old&&r.meter.writes()==n);
}
template<unsigned N> static void keys(){
    auto clean=seed<N>(true);CHECK(run<N>(clean,cases[1]));
    const auto w=clean.img.oracle;
    for(unsigned mask=1;mask<(1u<<N);++mask){
        auto r=clean;
        for(unsigned j=0;j<N;++j)if(mask&(1u<<j))r.img.nv.keys[(w.serial-j)%N]={};
        const auto old=r.img;auto n=r.meter.writes();
        Disk<N> disk(r,10);
        CHECK(disk.boot()==((mask&3)?State::Ambiguous:State::Sealed));
        CHECK(r.img==old&&n==r.meter.writes());
    }
    for(unsigned j=0;j<2;++j){
        auto r=clean;
        (j?r.img.oracle.head:r.img.oracle.prior)[0]^=1;
        Disk<N> disk(r,10);auto old=r.img;
        CHECK(disk.boot()==State::Ambiguous&&old==r.img);
    }
    auto r=seed<N>(false);
    r.hook=[](Rig& x,const string& tag){
        if(tag!="cp.after")return true;
        x.img.nv.keys[3%N][12]^=1;return false;
    };
    CHECK(!run<N>(r,cases[0])&&r.meter.cp==1&&!r.meter.cas);
    r.hook={};Disk<N> d(r,10);auto old=r.img;
    CHECK(d.boot()==(N==2?State::Ambiguous:State::Sealed)&&old==r.img);
}
static void history(){
    std::ofstream csv("history.csv");CHECK(csv);
    csv<<"previous,delete,first,event,second,event2,result\n";
    unsigned first=0,second=0,orphans=0;
    for(int prev:{1,4})for(int action:{2,3}){
        auto base=seed<3>(true);CHECK(run<3>(base,cases[prev],7));
        base.events.clear();base.meter={};
        auto done=base;CHECK(run<3>(done,cases[action]));
        Files goal{};
        if(action==2){goal[mu::Original]="raw";goal[mu::OriginalDate]="date";}
        CHECK(done.img.sd.files==goal);
        for(unsigned i=1;i<=done.events.size();++i){
            auto cut=interrupt<3>(base,cases[action],i),one=cut;
            auto state=checkRestart<3>(one,base.img,goal,3);
            ++first;orphans+=state==State::OrphanedBound;
            auto row=[&](unsigned j,const string& event){
                csv<<(prev==1?"done":"aborted")<<','<<cases[action].name<<','<<i<<','
                   <<done.events[i-1]<<','<<j<<','<<event<<','<<(state==State::Sealed?"sealed":"orphan")<<'\n';
            };
            row(0,"none");
            for(unsigned j=1;j<=one.events.size();++j){
                auto twice=cut;twice.cut=j;
                try{Disk<> d(twice,3);d.boot();CHECK(false);}catch(Cut&){}
                twice.cut=0;
                CHECK(checkRestart<3>(twice,base.img,goal,4)==state);
                CHECK(twice.img.sd==one.img.sd&&twice.img.nv.mb==one.img.nv.mb);
                row(j,one.events[j-1]);++second;
            }
        }
    }
    csv.close();CHECK(csv&&first&&second&&orphans==40);
    std::cout<<"history first="<<first<<" nested="<<second<<" orphan="<<orphans<<'\n';
}
// A failed port call may have persisted none, a prefix, or the entire write.
static void faults(){
    unsigned count=0,torn=0,second=0;
    std::ofstream log("ports.csv");log<<"action,event,index,mode,recovery,result\n";
    for(const auto& op:cases){
        auto base=seed<3>(op.existing),done=base;
        CHECK(run<3>(done,op));
        for(unsigned i=0;i<done.events.size();++i){
            auto tag=done.events[i];
            if(tag.find("stage")==0||tag.find("move")==0||tag.find("drop")==0)continue;
            const bool after=tag.find(".after")!=string::npos;
            for(int mode=0;mode<=2;++mode){
                if(mode==1&&(!after||tag=="oracle.after"))continue;
                if(mode==2&&tag!="cp.after")continue;
                auto r=base;
                auto prior=i?interrupt<3>(base,op,i).img:base.img;
                bool hit=false,damaged=false;
                r.hook=[&](Rig& x,const string& event){
                    if(x.events.size()!=i+1)return true;
                    CHECK(event==tag);hit=true;
                    if(mode==2){x.badRead=true;return true;}
                    if(mode==1){
                        auto tear=[&](auto& slots,const auto& old,size_t n){
                            for(unsigned k=0;k<slots.size();++k)if(slots[k]!=old[k]){
                                auto full=slots[k];

                                std::copy(old[k].begin()+n,old[k].end(),slots[k].begin()+n);
                                damaged=slots[k]!=old[k]&&slots[k]!=full;
                            }
                        };
                        if(tag=="cp.after")tear(x.img.nv.keys,prior.nv.keys,120);
                        else if(tag.find("mut")==0){
                            for(unsigned k=0;k<2;k++){
                                auto& s=x.img.sd.slots[k];auto& old=prior.sd.slots[k];
                                if(s==old)continue;
                                const auto full=s;
                                s.resize(512);if(!old.empty())s+=old.substr(512);
                                damaged=s!=old&&s!=full;
                            }
                        }else tear(x.img.nv.mb,prior.nv.mb,70);
                    }
                    return false;
                };
                CHECK(!run<3>(r,op)&&hit);
                r.hook={};r.badRead=false;r.events.clear();r.meter={};
                auto start=r;
                log<<op.name<<','<<tag<<','<<i+1<<','<<mode<<",0,";
                if(damaged&&tag!="cp.after"){
                    stop(r);++torn;log<<"blocked\n";
                }else{
                    auto state=checkRestart<3>(r,base.img,done.img.sd.files,3);
                    log<<(state==State::Sealed?"sealed":"orphan")<<'\n';
                    for(unsigned j=0;j<r.events.size();++j){
                        const auto& event=r.events[j];
                        if(event!="cp.after"&&event!="oracle.after")continue;
                        auto retry=start;bool tripped=false;
                        retry.hook=[&](Rig& a,const string& name){
                            if(a.events.size()!=j+1)return true;
                            CHECK(name==event);tripped=true;
                            if(name=="cp.after")a.img.nv.keys[(a.img.oracle.serial+1)%3][55]^=1;
                            return false;
                        };
                        Disk<> disk(retry,3);
                        CHECK(disk.boot()!=State::Sealed&&tripped);
                        retry.hook={};
                        CHECK(checkRestart<3>(retry,base.img,done.img.sd.files,4)==state);
                        CHECK(retry.img.sd==r.img.sd&&retry.img.nv.mb==r.img.nv.mb);
                        CHECK(state==State::Sealed);
                        log<<op.name<<','<<tag<<','<<i+1<<','<<mode<<','<<j+1<<",sealed\n";
                        ++second;
                    }
                }
                ++count;
            }
        }
    }
    log.close();CHECK(log&&torn&&second);
    std::cout<<"port faults="<<count<<" damaged="<<torn<<" nested="<<second<<'\n';
}
int main(){
    std::cout<<std::unitbuf;
    test("N=2 and N=3 witnessed keys, unconfirmed candidate and witness corruption",[]{keys<2>();keys<3>();});
    test("Deletion after DONE and ABORTED, including second failure",history);
    test("Short writes, rejection, failed readback and missing acknowledgement",faults);
    test("Release persisted exactly once and missing slots refuse recovery",[]{
        auto r=seed<3>(true),done=r;CHECK(run<3>(done,cases[3]));
        auto at=std::find(done.events.begin(),done.events.end(),"release.after");
        CHECK(at!=done.events.end());
        auto broken=interrupt<3>(r,cases[3],unsigned(at-done.events.begin()+1));
        CHECK(checkRestart<3>(broken,r.img,Files{},3)==State::Sealed);
        CHECK(!broken.meter.mb&&!broken.meter.tree&&!broken.meter.mut&&broken.meter.cas==1&&broken.meter.cp==1);
        for(int i=1;i<4;++i){
            auto copy=done;for(int j=0;j<2;++j)if(i&(1<<j))copy.img.sd.slots[j].clear();
            stop(copy);
        }
    });
}

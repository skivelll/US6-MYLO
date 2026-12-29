#include "medium_file_model.hpp"
static C execute(Rig& r,const fs::path& path,Injection& inj,const Scenario& s,bool invalid=false,bool badRecipe=false){
    Mirror io(r,path,inj,2);
    Disk<> d(r,2);mu::Core<Disk<>> core(d);mu::Key key;mu::Plan plan;
    if(auto rc=core.inspect(31,key);rc!=C::Ok)return rc;
    const bool put=s.action==A::Put;
    string data=invalid?string("not-a-jpeg"):payload,settings=badRecipe?"{bad}":recipe;
    const mu::Fact jpg{data.size(),hashOf(data)},rec{settings.size(),hashOf(settings)};
    if(auto rc=core.prepare(key,s.action,put?jpg:mu::Fact{},put?rec:mu::Fact{},plan);rc!=C::Ok)return rc;
    if(put){
        for(size_t pos=0;pos<data.size();pos+=480){
            auto rc=core.chunk(plan,false,pos,data.substr(pos,480));if(rc!=C::Ok)return rc;
        }
        if(auto rc=core.chunk(plan,true,0,settings);rc!=C::Ok)return rc;
    }
    if(auto rc=s.cancel?core.abort(plan):core.commit(plan,true);rc!=C::Ok)return rc;
    CHECK(d.lock());bool retired=d.worker().retire();d.unlock();
    return retired?C::Ok:C::Recovery;
}
static State restart(const fs::path& path,Injection& inj,Byte boot,bool clone=false){
    auto r=loadTree(path);if(clone)r.img.sd.cid[1]=7;
    if(r.img.sd.foreign||r.loseWitness)return State::Ambiguous;
    Mirror io(r,path,inj,boot);Disk<> disk(r,boot);
    auto state=disk.boot();CHECK(encodeTree(r.img)==tree(path));return state;
}
static void terminal(const fs::path& path,const Files& expected){
    auto r=loadTree(path);const auto& img=r.img;
    CHECK(!img.sd.foreign&&img.sd.files==expected);
    if(!expected[mu::Original].empty())CHECK(hashOf(img.sd.files[mu::Original])==hashOf(original));
    Frame head;auto n=img.oracle.serial;
    CHECK(decode(img.nv.keys[n%3],head)&&head.serial==n&&head.step==Step::Sealed);
    CHECK(!(head.ledger&1)&&mu::detail::terminal(head.phase));
    for(unsigned i=0;i<2;++i){
        auto& bytes=img.sd.slots[i];
        if(bytes.empty()){CHECK(head.seq<2);continue;}
        Record rec;CHECK(rec.decode(bytes)&&rec.encode()==bytes&&(rec.seq&1)==i);
        CHECK(rec.seq==head.seq||rec.seq+1==head.seq);
        if(rec.seq==head.seq)CHECK(rec.phase==head.phase);
    }
}
static unsigned uniqueId=0;
static fs::path nextPath(){return "case"+std::to_string(++uniqueId);}
static void matrix(){
    std::ofstream csv("filesystem.csv");CHECK(csv);
    csv<<"operation,index,event,result\n";
    unsigned total=0,orphan=0;
    for(auto s:cases){
        auto path=nextPath();auto ref=initial(path,s.existing);const auto start=ref.img;
        auto end=goal(s,start.sd.files);Injection trace;
        CHECK(execute(ref,path,trace,s)==C::Ok);terminal(path,end);
        unsigned index=0;
        for(const auto& event:trace.points){
            auto p=nextPath();auto r=initial(p,s.existing);Injection cut;cut.at=++index;
            try{execute(r,p,cut,s);CHECK(false);}catch(Stop&){}
            CHECK(cut.points.size()==index&&cut.points.back()==event);
            auto before=tree(p);auto saved=loadTree(p);
            Injection reboot;State status=restart(p,reboot,3);
            if(status==State::OrphanedBound){
                CHECK(saved.img.sd.files==start.sd.files&&tree(p)==before&&reboot.points.empty());
                ++orphan;
            }else{
                CHECK(status==State::Sealed);
                terminal(p,durableCommit(saved.img,start)?end:start.sd.files);
            }
            auto final=tree(p);Injection repeat;
            CHECK(restart(p,repeat,4)==status&&tree(p)==final&&repeat.points.empty());
            csv<<s.name<<','<<index<<','<<event<<','<<(status==State::Sealed?"sealed":"orphan")<<'\n';
            ++total;
        }
        std::cout<<s.name<<" boundaries="<<index<<'\n';
    }
    csv.close();CHECK(csv&&orphan&&total>500);
    std::cout<<"filesystem total="<<total<<" orphan="<<orphan<<'\n';
}
static void negatives(){
    for(string tag:{"stage","mut1","mut2","mut3","mut4","mut5"}){
        auto path=nextPath();auto r=initial(path,true);auto old=r.img.sd.files;
        Injection fail;fail.truncateTag=tag;
        try{execute(r,path,fail,cases[1]);CHECK(false);}catch(Stop&){}
        const auto before=tree(path);Injection restore;
        auto status=restart(path,restore,3);
        if(tag=="stage"){
            CHECK(status==State::Sealed);terminal(path,old);
        }else{
            CHECK(status==State::Ambiguous&&restore.points.empty()&&tree(path)==before);
            CHECK(readFile(path/role(mu::Original,""))==original);
        }
    }
    // 32 KiB allocation model from the B2 design. The old group is never
    // credited as free. A one-cluster deficit blocks even a deletion.
    for(auto s:cases)for(bool enough:{false,true}){
        auto path=nextPath();auto r=initial(path,s.existing);Injection f;
        const uint64_t cluster=32768;
        auto required=(s.action==A::Put?(payload.size()+cluster-1)/cluster+9:7)*cluster;
        auto freeBytes=required-(enough?0:cluster);
        r.noSpace=freeBytes<required;
        auto old=tree(path);
        auto rc=execute(r,path,f,s);
        if(enough)CHECK(rc==C::Ok);
        else CHECK(rc!=C::Ok&&f.points.empty()&&tree(path)==old);
    }
    for(int i=0;i<5;++i){
        auto p=nextPath();auto r=initial(p,true);auto old=r.img.sd.files;Injection f;
        if(i==0)r.available=payload.size()+1024+2*640-1;
        if(i==1)r.noSpace=true;
        auto rc=execute(r,p,f,cases[1],i==2,i==3);
        if(i==4){CHECK(rc==C::Ok);continue;}
        CHECK(rc!=C::Ok);
        if(i<2)CHECK(f.points.empty());
        if(i==2)CHECK(rc==C::BadJpeg);
        if(i==3)CHECK(rc==C::BadRecipe);
        Injection check;CHECK(restart(p,check,3)==State::Sealed);terminal(p,old);
    }
    for(string n:{"legacy.TXN","original.JPG.collision","other.stage.jpg","mut0"}){
        auto p=nextPath();initial(p,true);saveFile(p/"sd"/n,"");
        auto originalTree=tree(p);Injection check;
        CHECK(restart(p,check,3)==State::Ambiguous&&tree(p)==originalTree&&check.points.empty());
    }
}
static void audit(int argc,char** argv){
    const string task=argv[1];const fs::path p="resume";
    Injection inj;
    if(task=="start"){
        CHECK(argc==3);auto r=initial(p,true);inj.hard=true;inj.at=unsigned(std::stoul(argv[2]));
        CHECK(execute(r,p,inj,cases[1])==C::Ok);
        std::ofstream trace("trace.txt");for(auto& e:inj.points)trace<<e<<'\n';
        trace.close();CHECK(trace);return;
    }
    CHECK(argc==3);inj.hard=true;inj.at=unsigned(std::stoul(argv[2]));
    auto old=tree(p);
    auto state=restart(p,inj,task=="recover"?3:4,task=="clone");
    if(task=="blocked"||task=="clone"){
        CHECK(state==State::Ambiguous&&tree(p)==old&&inj.points.empty());return;
    }
    CHECK(state==State::Sealed);
    if(task=="stable")CHECK(tree(p)==old&&inj.points.empty());
    if(task=="recover")return;
    auto f=seed<3>(true).img.sd.files;
    f[mu::Original]=original;f[mu::Edit]=previous;f[mu::Meta]=meta(previous,"null");
    if(task=="new")terminal(p,goal(cases[1],f));
    else if(task=="old")terminal(p,f);
    else CHECK(task=="stable");
}
int main(int argc,char** argv){
    std::cout<<std::unitbuf;
    try{
        CHECK(readFile("sandbox.id")=="MYLO-B2-host");
        original=readFile("a.jpg");previous=readFile("b.jpg");payload=readFile("c.jpg");
        if(argc>1){audit(argc,argv);return 0;}
        test("Short writes, invalid JPEG/recipe, no space, foreign scratch",negatives);
        test("Filesystem cuts, re-open, exact originals, slots and no repeated writes",matrix);
    }catch(const std::exception& e){std::cerr<<e.what()<<" case="<<uniqueId<<'\n';return 1;}
}

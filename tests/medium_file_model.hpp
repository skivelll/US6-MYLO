#pragma once
#include "medium_fixture.hpp"
#include "mylo/medium_arbiter.hpp"
#include <filesystem>
#include <map>
#include <cstdio>
#include <cstdlib>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif
namespace fs=std::filesystem;
namespace vol=mylo::medium::volume;
using Tree=std::map<string,string>;
static string original,previous,payload;
static const string recipe=R"({"bands":false,"filter":1,"turns":1,"shakal":false,"stamp":0})";
static string meta(const string& jpeg,const string& settings){
    return R"({"version":1,"source_id":")"+string(32,'a')+R"(","number":31,"original_sha256":")"+
        hashOf(original)+R"(","edit_sha256":")"+hashOf(jpeg)+R"(","recipe":)"+settings+"}";
}
static string readFile(const fs::path& p){
    CHECK(fs::is_regular_file(p)&&!fs::is_symlink(p)&&fs::file_size(p)<65536);
    std::ifstream f(p,std::ios::binary);
    string s(static_cast<size_t>(fs::file_size(p)),0);f.read(s.data(),s.size());CHECK(f);return s;
}
static void saveFile(const fs::path& p,const string& s){
    std::ofstream f(p,std::ios::binary);f.write(s.data(),s.size());f.close();CHECK(f);
}
static Tree tree(const fs::path& p){
    Tree t;
    for(auto& f:fs::recursive_directory_iterator(p)){
        CHECK(!f.is_symlink());
        if(!f.is_directory())t[f.path().lexically_relative(p).generic_string()]=readFile(f.path());
    }
    return t;
}
template<class B> static string raw(const B& b){return string(reinterpret_cast<const char*>(b.data()),b.size());}
static string witness(const Witness& w){
    string v;for(unsigned j=0;j<8;++j)v+=char(w.serial>>(8*j));return v+raw(w.head)+raw(w.prior);
}
static string role(int i,const string& owner){
    static const string names[]={"original.jpg","edit.jpg","meta.m02","original.date","edit.date"};
    CHECK(i>=0&&i<3*mu::Count);
    if(i<mu::Count)return "sd/"+names[i];
    CHECK(owner.size()==32&&owner.find_first_not_of("0123456789abcdef")==string::npos);
    return "sd/"+owner+(i<2*mu::Count?".backup.":".stage.")+names[i%mu::Count];
}
static string slot(unsigned i){return "sd/mut"+std::to_string(i);}
static string mb(unsigned i){return "device/mb"+std::to_string(i);}
static string cp(unsigned i){return "device/cp"+std::to_string(i);}
static const string proof="oracle/witness";
static Tree encodeTree(const Image& img){
    Tree t{{proof,witness(img.oracle)},{"sd/unrelated","preserve"}};
    for(unsigned i=0;i<3;++i)if(img.nv.keys[i]!=Bytes{})t[cp(i)]=raw(img.nv.keys[i]);
    for(unsigned i=0;i<2;++i){
        if(img.nv.mb[i]!=Blob{})t[mb(i)]=raw(img.nv.mb[i]);
        if(!img.sd.slots[i].empty())t[slot(i)]=img.sd.slots[i];
    }
    for(int i=0;i<3*mu::Count;++i)if(!img.sd.files[i].empty())t[role(i,img.sd.owner)]=img.sd.files[i];
    return t;
}
static Rig loadTree(const fs::path& path){
    auto t=tree(path);Rig r;auto& img=r.img;auto& w=img.oracle;
    if(t.count(proof)&&t.at(proof).size()==72){
        const auto& v=t.at(proof);
        for(unsigned i=0;i<8;++i)w.serial|=uint64_t(Byte(v[i]))<<(8*i);
        std::copy_n(v.begin()+8,32,w.head.begin());std::copy_n(v.begin()+40,32,w.prior.begin());
    }else r.loseWitness=true;
    auto fetch=[&](const string& key,auto& bytes){
        if(t.count(key)&&t.at(key).size()==bytes.size())std::copy_n(t.at(key).begin(),bytes.size(),bytes.begin());
    };
    for(unsigned i=0;i<3;++i)fetch(cp(i),img.nv.keys[i]);
    for(unsigned i=0;i<2;++i){
        fetch(mb(i),img.nv.mb[i]);if(t.count(slot(i)))img.sd.slots[i]=t.at(slot(i));
    }
    for(const auto& item:t){
        const auto& n=item.first;
        if(n.rfind("sd/",0)==0&&n.size()>35){
            auto id=n.substr(3,32);
            if(id.find_first_not_of("0123456789abcdef")==string::npos)img.sd.owner=id;
        }
    }
    for(int i=0;i<(img.sd.owner.empty()?1:3)*mu::Count;++i){
        auto n=role(i,img.sd.owner);if(t.count(n))img.sd.files[i]=t.at(n);
    }
    img.sd.foreign=encodeTree(img)!=t;
    return r;
}
static Rig initial(const fs::path& path,bool existing){
    CHECK(fs::create_directory(path));
    for(auto n:{"sd","device","oracle"})CHECK(fs::create_directory(path/n));
    auto r=seed<3>(existing);auto& f=r.img.sd.files;
    f[mu::Original]=original;
    if(existing){f[mu::Edit]=previous;f[mu::Meta]=meta(previous,"null");}
    for(const auto& [name,s]:encodeTree(r.img))saveFile(path/name,s);
    return r;
}
static Files goal(const Scenario& s,Files f){
    if(s.cancel)return f;
    if(s.action==A::DeletePhoto)return {};
    f[mu::EditDate].clear();
    f[mu::Edit]=s.action==A::Put?payload:"";
    f[mu::Meta]=s.action==A::Put?meta(payload,recipe):"";
    return f;
}
struct Stop{};
struct Injection {
    unsigned at=0;
    bool hard=false;string truncateTag;
    std::vector<string> points;
    void hit(const string& label){
        points.push_back(label);
        if(at&&points.size()==at){
            if(hard)std::_Exit(86);
            throw Stop{};
        }
    }
};
static void syncFile(std::FILE* f){
    CHECK(std::fflush(f)==0);
#ifdef _WIN32
    CHECK(_commit(_fileno(f))==0);
#else
    CHECK(fsync(fileno(f))==0);
#endif
}
// Synthetic mirror: the actual files are authoritative at each restart.
// The worker uses a checked RAM snapshot for reads during a single operation.
struct Mirror {
    Rig& r;fs::path dir;Injection& inj;Image old;
    vol::Arbiter arb;vol::Token token;
    vol::MediumId card{{1},{1},{1},{1}};
    Mirror(Rig& a,fs::path p,Injection& f,Byte boot):r(a),dir(p),inj(f),old(r.img){
        card.boot[0]=boot;card.mount[0]=boot;card.cid=r.img.sd.cid;card.source.fill(0xaa);
        CHECK(arb.attach(card,true)&&arb.drain(vol::Mode::Exclusive,0,10,true)&&arb.finishDrain(1,true));
        CHECK(arb.acquire(vol::Mode::Exclusive,boot,{boot},token));
        r.pinned=[this]{return arb.pin(token,card);};
        r.validateJpeg=[](const string& s){return s==payload;};
        r.validateRecipe=[](const string& s){return s==recipe;};
        r.hook=[this](Rig&,const string& event){
            if(!arb.pin(token,card))return false;
            if(event.find(".before")!=string::npos)return true;
            vol::Transfer x;CHECK(arb.begin(token,card,true,1,30,x));
            try{persist(event);}catch(const Stop&){arb.revoke();throw;}
            CHECK(arb.complete(x,card,2,true));old=r.img;return true;
        };
    }
    ~Mirror(){r.hook={};r.pinned={};}
    void write(const string& name,const string& bytes,const string& tag,size_t offset){
        const auto path=dir/name;
        inj.hit(tag+".write.before");
        CHECK(bytes.size()>offset&&(!offset||fs::file_size(path)==offset));
        auto* file=std::fopen(path.string().c_str(),offset?"ab":"wb");CHECK(file);
        try{
            auto n=bytes.size()-offset;
            if(inj.truncateTag==tag)n=std::min<size_t>(512,n-1);
            auto actual=std::fwrite(bytes.data()+offset,1,n,file);
            if(actual!=bytes.size()-offset){syncFile(file);throw Stop{};}
            inj.hit(tag+".write.after");inj.hit(tag+".sync.before");syncFile(file);inj.hit(tag+".sync.after");
            inj.hit(tag+".close.before");auto rc=std::fclose(file);file=nullptr;CHECK(rc==0);
            inj.hit(tag+".close.after");
        }catch(...){if(file)std::fclose(file);throw;}
        inj.hit(tag+".verify.before");CHECK(readFile(path)==bytes);inj.hit(tag+".verify.after");
    }
    void persist(const string& event){
        auto tag=event.substr(0,event.find('.'));
        auto before=encodeTree(old),after=encodeTree(r.img);
        string from,to;
        for(const auto& [n,v]:before)if(!after.count(n)){CHECK(from.empty());from=n;}
        for(const auto& [n,v]:after)if(!before.count(n)||before.at(n)!=v){CHECK(to.empty());to=n;}
        if(to.empty()&&tag=="cp")to=cp(unsigned((old.oracle.serial+1)%3));
        if(tag=="move"){
            CHECK(!from.empty()&&!to.empty()&&!fs::exists(dir/to)&&readFile(dir/from)==after.at(to));
            inj.hit("rename.before");fs::rename(dir/from,dir/to);inj.hit("rename.after");
            CHECK(!fs::exists(dir/from)&&readFile(dir/to)==after.at(to));
        }else if(tag=="drop"){
            CHECK(!from.empty()&&to.empty()&&readFile(dir/from)==before.at(from));
            inj.hit("unlink.before");CHECK(fs::remove(dir/from));inj.hit("unlink.after");
            CHECK(!fs::exists(dir/from));
        }else if(to==proof){
            CHECK(from.empty()&&readFile(dir/to)==before.at(to));
            inj.hit("cas.before");saveFile(dir/to,after.at(to));CHECK(readFile(dir/to)==after.at(to));inj.hit("cas.after");
        }else{
            CHECK(from.empty()&&!to.empty());
            write(to,after.at(to),tag,tag=="stage"&&before.count(to)?before.at(to).size():0);
        }
    }
};

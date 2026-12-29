#include "test.hpp"
#include "../src/album_files.hpp"
#include "mylo/photo_delete_preflight.hpp"
#include <map>
#include <functional>
#include <vector>

namespace check=mylo::delete_preflight;
namespace mu=mylo::mutations;
using std::string;
using mylo::revision::digest_bytes;
static string hash(const string& bytes){
    return digest_bytes(reinterpret_cast<const uint8_t*>(bytes.data()),bytes.size());
}
static const string source(32,'a'),root="/DCIM/100MYLO/";
static string file(unsigned role){return root+check::names(31).at(role);}
static const string recipe=R"({"bands":false,"filter":0,"turns":1,"shakal":0,"stamp":0})";
struct Fake {
    std::map<string,string> files;
    std::vector<check::Entry> entries;
    unsigned pin_calls=0, reads=0,writes=0,lose_pin_at=0;
    bool enumeration_error=false,stat_error=false,hash_mismatch=false,flip_identity=false;
    bool pin(){return ++pin_calls!=lose_pin_at&&(lose_pin_at==0||pin_calls<lose_pin_at);}
    string hash(const string& bytes){return ::hash(bytes);}
    void populate(bool edit=true,bool dates=true,const string& settings=recipe){
        files["/MYLO.ID"]=source;files[file(mu::Original)]="raw";
        if(edit){
            files[file(mu::Edit)]="edited";
            files[file(mu::Meta)]="{\"version\":1,\"source_id\":\""+source+
                "\",\"number\":31,\"original_sha256\":\""+hash("raw")+
                "\",\"edit_sha256\":\""+hash("edited")+"\",\"recipe\":"+settings+"}";
        }
        if(dates){files[file(mu::OriginalDate)]="2024-02-29";if(edit)files[file(mu::EditDate)]="2026-12-24";}
        files[root+"MYLO_000032.JPG"]="unrelated";
        refresh();
    }
    void refresh(){
        entries.clear();
        for(auto& [n,bytes]:files)if(n.compare(0,root.size(),root)==0)
            entries.push_back({n.substr(root.size()),"",bytes.size(),true});
    }
    template<class Visitor> bool list(Visitor visitor){
        ++reads;
        for(auto& e:entries)if(!visitor(e))return false;
        return !enumeration_error;
    }
    bool text(const string& path,uint64_t limit,string& out){
        ++reads;auto i=files.find(path);
        if(i==files.end()||i->second.size()>limit)return false;
        out=i->second;
        if(path=="/MYLO.ID"&&flip_identity)files[path]=string(32,'b');
        return true;
    }
    check::Lookup fact(const string& path,uint64_t limit,mu::Fact& out){
        ++reads;out={};if(stat_error)return check::Lookup::Error;
        auto i=files.find(path);
        if(i==files.end())return check::Lookup::Missing;
        if(i->second.empty()||i->second.size()>limit)return check::Lookup::Error;
        out={i->second.size(),hash(i->second)};
        if(hash_mismatch&&path==file(mu::Meta))out.sha=hash("different");
        return check::Lookup::Present;
    }
};
static check::Result inspect(Fake& f,mu::Code code=mu::Code::Ok){
    check::Result r;
    auto before=f.files;
    CHECK(check::scan(f,source,31,r)==code);
    if(!f.flip_identity)CHECK(before==f.files);
    CHECK(!f.writes);
    if(code!=mu::Code::Ok)CHECK(!r.number);
    return r;
}
int main(){
    test("Canonical product album role paths, exact SHA and unrelated file isolation",[]{
        Fake f;f.populate();
        auto r=inspect(f);
        CHECK(r.number==31&&r.source==source);
        CHECK(r.facts[mu::Original].sha==hash("raw"));
        CHECK(r.facts[mu::Edit].sha==hash("edited"));
        CHECK(r.paths[mu::Original]=="/DCIM/100MYLO/MYLO_000031.JPG");
        CHECK(r.paths[mu::Edit]=="/DCIM/100MYLO/MYLO_000031_EDIT_0001.JPG");
        CHECK(r.paths[mu::Meta]=="/DCIM/100MYLO/MYLO_000031.M02");
        CHECK(r.paths[mu::OriginalDate]=="/DCIM/100MYLO/MYLO_000031.JPG.date");
        CHECK(r.paths[mu::EditDate]=="/DCIM/100MYLO/MYLO_000031_EDIT_0001.JPG.date");
        CHECK(r.count(mu::Action::DeletePhoto)==(std::make_pair(2u,3u)));
        CHECK(r.count(mu::Action::DeleteEdit)==(std::make_pair(1u,2u)));
        for(bool dates:{false,true}){
            Fake only;only.populate(false,dates);auto original=inspect(only);
            CHECK(!original.facts[mu::Edit]);
            CHECK(original.count(mu::Action::DeletePhoto)==std::make_pair(1u,unsigned(dates)));
        }
    });
    test("Ambiguous names, duplicates, aliases, old edits, directory roles and foreign legacy residue block",[]{
        for(auto name:{"MYLO_000031_EDIT_0002.JPG","mylo_000031.jpg","MYLO_000031.JPG",
                       "MYLO_000031_foo.JPG","MYLO_000031.JPG ","MYLO_0000310.JPG"}){
            Fake f;f.populate();f.entries.push_back({name,"",3,true});
            inspect(f,mu::Code::Conflict);
        }
        Fake alias;alias.populate();alias.entries.push_back({"UNRELATED.JPG","MYLO_000031.JPG",3,true});
        inspect(alias,mu::Code::Conflict);
        Fake dir;dir.populate();for(auto& e:dir.entries)if(e.name=="MYLO_000031.JPG")e.regular=false;
        inspect(dir,mu::Code::Conflict);
        for(auto name:{"MYLO_000032.CAP","MYLO_000097_EDIT_0001.JPG.NEW","MYLO_000080.JPG.TMP","MYLO_000066.TXN"}){
            Fake f;f.populate();f.entries.push_back({name,"",3,true});
            inspect(f,mu::Code::Recovery);
        }
    });
    test("Reject unproven source and stale source before and after inventory",[]{
        Fake f;f.populate();f.files.erase("/MYLO.ID");
        inspect(f,mu::Code::WrongCard);
        Fake g;g.populate();g.files["/MYLO.ID"]=string(32,'b');
        inspect(g,mu::Code::WrongCard);
        Fake h;h.populate();h.flip_identity=true;inspect(h,mu::Code::WrongCard);
    });
    test("Orphaned sidecars and edit provenance must not become a deletion plan",[]{
        Fake f;f.populate();f.files.erase(file(mu::Original));f.refresh();inspect(f,mu::Code::Conflict);
        Fake g;g.populate();g.files.erase(file(mu::Edit));g.refresh();inspect(g,mu::Code::Conflict);
        Fake h;h.populate();h.files.erase(file(mu::Meta));h.refresh();inspect(h,mu::Code::Conflict);
        Fake i;i.populate(false,false);i.files.erase(file(mu::Original));i.refresh();inspect(i,mu::Code::NotFound);
    });
    test("Actual M02 metadata source, hashes, number and strict canonical schema",[]{
        for(auto r:{string("null"),recipe,
            string(R"({"bands":true,"filter":8,"turns":2,"shakal":3,"stamp":20240229,"base":1,"p":[-100,0,100,7]})")}){
            Fake f;f.populate(true,true,r);inspect(f);
        }
        for(auto r:{string("null,\"number\":31"),string("null} {"),string("{}"),string("true"),
            string(R"({"bands":true,"filter":8,"turns":2,"shakal":3,"stamp":20240230,"base":1,"p":[-100,0,100,7]})"),
            string(R"({"bands":true,"filter":8,"turns":2,"shakal":3,"stamp":0,"base":1,"p":[-101,0,100,7]})")}){
            Fake f;f.populate(true,true,r);inspect(f,mu::Code::Conflict);
        }
        for(const auto& value:{source,hash("raw"),hash("edited"),string("\"number\":31")}){
            Fake f;f.populate();
            auto& meta=f.files[file(mu::Meta)];auto pos=meta.find(value);CHECK(pos!=string::npos);
            meta.replace(pos,value.size(),string(value.size(),'b'));f.refresh();inspect(f,mu::Code::Conflict);
        }
        Fake f;f.populate();f.files[file(mu::OriginalDate)]="2023-02-29";f.refresh();inspect(f,mu::Code::Conflict);
    });
    test("Incomplete directory list, absent or changed data, and lease loss anywhere block",[]{
        Fake f;f.populate();f.enumeration_error=true;inspect(f,mu::Code::Io);
        Fake g;g.populate();g.stat_error=true;inspect(g,mu::Code::Io);
        Fake h;h.populate();h.hash_mismatch=true;inspect(h,mu::Code::Conflict);
        Fake equal;equal.populate();equal.files.erase(file(mu::Edit));inspect(equal,mu::Code::Stale);
        Fake observed;observed.populate(false,false);observed.files[file(mu::Edit)]="new";inspect(observed,mu::Code::Stale);
        Fake good;good.populate();inspect(good);const auto boundaries=good.pin_calls;
        for(unsigned loss=1;loss<=boundaries;++loss){
            Fake fail;fail.populate();fail.lose_pin_at=loss;inspect(fail,mu::Code::WrongCard);
        }
    });
    test("Deletion-specific recovery proof: unique complete preimages in APPLYING, exact terminal shape",[]{
        for(auto action:{mu::Action::DeleteEdit,mu::Action::DeletePhoto}){
            Fake f;f.populate();auto view=inspect(f);
            mu::detail::Record r; r.seq=3;r.generation=1;r.phase=mu::Phase::Applying;
            r.action=action;r.number=31;r.source=source;r.mount=string(32,'b');
            r.id=string(32,'c');r.digest=string(64,'d');r.before=view.facts;
            if(action==mu::Action::DeleteEdit){
                r.after[mu::Original]=r.before[mu::Original];r.after[mu::OriginalDate]=r.before[mu::OriginalDate];
            }
            check::RecoveryTree tree;tree.live=r.before;
            CHECK(check::prove(r,tree));
            for(unsigned i=0;i<mu::Count;++i)if(r.before[i]!=r.after[i]){
                auto lost=tree;lost.live[i]={};
                CHECK(!check::prove(r,lost));
                auto duplicate=tree;duplicate.scratch_owner=r.id;duplicate.backup[i]=r.before[i];
                CHECK(!check::prove(r,duplicate));
                tree.scratch_owner=r.id;tree.backup[i]=r.before[i];tree.live[i]={};
                CHECK(check::prove(r,tree));
            }
            auto unavailable=tree;unavailable.scratch_owner=string(32,'e');
            CHECK(!check::prove(r,unavailable));
            auto unknown=tree;unknown.foreign_private=true;CHECK(!check::prove(r,unknown));
            auto staged=tree;staged.stage[mu::Edit]=r.before[mu::Edit];CHECK(!check::prove(r,staged));
            r.phase=mu::Phase::Committed;CHECK(check::prove(r,tree));
            for(auto& back:tree.backup)back={};
            tree.scratch_owner.clear();
            CHECK(check::prove(r,tree));
            r.phase=mu::Phase::Done;CHECK(check::prove(r,tree));
            tree.live=r.before;CHECK(!check::prove(r,tree));
            r.phase=mu::Phase::Aborted;CHECK(check::prove(r,tree));
            r.after=r.before;CHECK(!check::prove(r,tree));
        }
    });
}


#pragma once
#include "mylo/photo_delete_preflight.hpp"
#include "mylo/medium_recovery.hpp"
#include "mylo/medium_arbiter.hpp"
#include <type_traits>

// Typed USB-only M02 adapter. Only a supplied Port that has externally
// qualified ownership, witness, and barriers can perform operations. No
// default instance, no authorization flag and no provisioning on open.
namespace mylo::delete_storage {
namespace pf=delete_preflight;
namespace mu=mutations;
namespace mr=medium::recovery;
namespace vol=medium::volume;
using std::string;
using medium::Id;
using medium::Read;
using medium::Blob;
using medium::Digest;
using Record=mu::detail::Record;

inline constexpr const char* album="/DCIM/100MYLO";
inline constexpr const char* priv="/.MYLO";
inline string slot(unsigned i){return i<=1?string(priv)+(i?"/MUT1.BIN":"/MUT0.BIN"):string{};}
inline string backup(const string& id,unsigned role){
    return role<mu::Count&&pf::hex(id,32)?string(priv)+"/B"+id+char('0'+role)+".BIN":string{};
}

// Only the new verified physical stage port (or an explicit native fake) opts
// into PUT. Legacy delete-only/test ports keep all prior restrictions.
template<class P,class=void> struct SupportsPut:std::false_type{};
template<class P> struct SupportsPut<P,std::void_t<decltype(P::supportsPut)>>:std::bool_constant<P::supportsPut>{};
inline string stage(const string& id,unsigned role){
    return (role==mu::Edit||role==mu::Meta)&&pf::hex(id,32)?string(priv)+"/S"+id+char('0'+role)+".BIN":string{};
}
template<class Port> class Storage {
    Port& io;
    const vol::MediumId card;
    unsigned number=0;
    string operation;
    bool held=false;

    bool identity(){
        string observed;
        return pin()&&io.text(revision::identity,32,observed)&&pin()&&observed==source;
    }
    template<class Consumer> bool listAt(const string& where,Consumer cb){
        if(!pin())return false;
        unsigned count=0;
        return io.list(where,[&](const pf::Entry& e){return ++count<=65536&&pin()&&cb(e);})&&pin();
    }
    bool parents(){
        const auto inspect=[&](const char* parent,const std::array<const char*,3>& dirs,bool root){
            std::array<unsigned,3> seen{};
            return listAt(parent,[&](const pf::Entry& e){
                const auto n=pf::fold(e.name),alias=pf::fold(e.alias);
                if(shot::residue(n)||shot::residue(alias))return false;
                for(unsigned i=0;i<dirs.size();i++)if(dirs[i]&&
                    (n==dirs[i]||(!alias.empty()&&alias==dirs[i]))){
                    return e.name==dirs[i]&&e.regular==(root&&i==2)&&++seen[i]==1;
                }
                return true;
            })&&seen[0]==1&&(!dirs[1]||seen[1]==1)&&(!dirs[2]||seen[2]==1);
        };
        return identity()&&inspect("/",{".MYLO","DCIM","MYLO.ID"},true)&&
            inspect("/DCIM",{"100MYLO",nullptr,nullptr},false)&&identity();
    }
    bool albumClean(){
        return listAt(album,[](const pf::Entry& e){
            const auto n=pf::fold(e.name),alias=pf::fold(e.alias);
            if(shot::residue(n)||shot::residue(alias)||n==".MYLO"||alias==".MYLO")return false;
            return !reserved_number(n)||(e.regular&&bool(parse_album_name(n)));
        });
    }
    bool privateTree(const string& owner,mu::Group* backups=nullptr,mu::Group* stages=nullptr,bool put=false){
        std::array<string,2+2*mu::Count> names{"MUT0.BIN","MUT1.BIN"};
        if(!owner.empty()){
            if(!pf::hex(owner,32)||put&&!SupportsPut<Port>::value)return false;
            for(unsigned i=0;i<mu::Count;++i)if(!put||(i!=mu::Original&&i!=mu::OriginalDate))names[2+i]=backup(owner,i).substr(string(priv).size()+1);
            if(put)for(unsigned i:{unsigned(mu::Edit),unsigned(mu::Meta)})names[2+mu::Count+i]=stage(owner,i).substr(string(priv).size()+1);
        }
        std::array<bool,2+2*mu::Count> seen{};
        std::array<uint64_t,2+2*mu::Count> size{};
        if(!listAt(priv,[&](const pf::Entry& e){
            if(!e.regular||!e.size)return false; // ambiguous zero-byte FAT entry is quarantined
            for(unsigned i=0;i<names.size();++i)if(!names[i].empty()){
                const auto expected=pf::fold(names[i]);
                if(pf::fold(e.name)!=expected&&(e.alias.empty()||pf::fold(e.alias)!=expected))continue;
                if(e.name!=names[i]||seen[i]||e.size>(i<2?640:pf::limit((i-2)%mu::Count))||
                   (i<2&&e.size!=640))return false;
                seen[i]=true;size[i]=e.size;return true;
            }
            return false;
        }))return false;
        if(backups)*backups={};if(stages)*stages={};
        for(unsigned i=2;i<names.size();++i)if(!names[i].empty()){
            auto* target=i<2+mu::Count?backups:stages;
            if(!target)continue;
            const auto role=(i-2)%mu::Count;mu::Fact f;
            if(!file(string(priv)+"/"+names[i],pf::limit(role),f)||bool(f)!=seen[i]||f.size!=size[i])return false;
            (*target)[role]=std::move(f);
        }
        return pin();
    }
    bool file(const string& path,uint64_t limit,mu::Fact& f){
        f={};
        if(path.empty()||!pin())return false;
        const auto rc=io.fact(path,limit,f);
        return pin()&&rc!=pf::Lookup::Error&&bool(f)==(rc==pf::Lookup::Present)&&pf::valid_fact(f,limit);
    }
    bool sealed(Record& newest){
        medium::Binding b;
        return worker().inspect(b,&newest)&&pin()&&
            (!newest.seq||(newest.source==source&&(newest.action!=mu::Action::Put||SupportsPut<Port>::value)));
    }

public:
    static constexpr bool supportsPut=SupportsPut<Port>::value;
    const string source,mount;
    const uint64_t epoch;
    uint64_t now=0;
    explicit Storage(Port& p,const vol::MediumId& m,uint64_t generation)
        :io(p),card(m),source(revision::hex(m.source.data(),m.source.size())),
         mount(revision::hex(m.mount.data(),m.mount.size())),epoch(generation){}
    Storage(const Storage&)=delete;
    Storage& operator=(const Storage&)=delete;
    bool lock(){
        if(held||!card.valid()||!io.enter(card,epoch))return false;
        held=true;now=io.clock();
        if(pin())return true;
        unlock();return false;
    }
    void unlock(){if(held){io.leave();held=false;}}
    bool pin(){return held&&io.pinned(card,epoch);}
    bool lease(const Digest& cid,const Id& id){return cid==card.cid&&id==card.mount&&pin();}
    mr::Worker<Storage> worker(){return mr::Worker<Storage>(*this,card.mount);}
    bool provision(){
        if(!lock())return false;
        struct Release{Storage& d;~Release(){d.unlock();}} done{*this};
        return worker().provision(card.cid,card.source,io.authorizeProvision());
    }
    bool virgin(){
        if(!parents()||!albumClean()||!privateTree({}))return false;
        for(unsigned i=0;i<3;i++)if(io.readEmptyCP(i)!=Read::Missing||!pin())return false;
        return true; // Worker separately checks a deliberately authorized virgin witness and all four slots.
    }
    bool reserved(const Record& r){return pin()&&io.reserved(r)&&pin();}
    bool room(uint64_t bytes){return pin()&&io.room(bytes)&&pin();}
    bool sha(const uint8_t* b,size_t n,Digest& d){
        return medium::journal_detail::unpack(io.digest(b,n),d)&&d!=Digest{};
    }
    string hash(const string& s){return io.digest(reinterpret_cast<const uint8_t*>(s.data()),s.size());}
    bool readWitness(mr::Witness& w){return pin()&&io.readWitness(w)&&pin();}
    bool cas(const mr::Witness& old,const mr::Witness& next){
        return pin()&&old.serial!=UINT64_MAX&&next.serial==old.serial+1&&next.prior==old.head&&
            next.head!=Digest{}&&io.cas(old,next)&&pin();
    }
    bool readCP(unsigned i,mr::Bytes& b){return i<3&&pin()&&io.readCP(i,b)&&pin();}
    bool writeCP(unsigned i,const mr::Bytes& b){return i<3&&pin()&&io.writeCP(i,b)&&pin();}
    Read read(unsigned i,Blob& b){
        if(i>=2||!pin())return Read::Error;
        auto rc=io.readMB(i,b);return pin()?rc:Read::Error;
    }
    bool write(unsigned i,const Blob& b){return i<2&&pin()&&io.writeMB(i,b)&&pin();}
    bool readSlot(unsigned i,string& returned){
        returned={};mu::Fact f;
        const auto p=slot(i);
        if(!file(p,640,f))return false;
        if(!f)return true;
        return f.size==640&&io.text(p,640,returned)&&pin()&&returned.size()==640&&hash(returned)==f.sha;
    }
    bool publish(unsigned i,const string& bytes){
        Record r;const auto p=slot(i);
        if(p.empty()||!r.decode(bytes)||r.encode()!=bytes||(r.seq&1)!=i||
           r.source!=source||(r.action==mu::Action::Put&&!supportsPut)||!pin())return false;
        if(!io.writeSync(p,bytes)||!pin())return false;
        string check;
        return readSlot(i,check)&&check==bytes;
    }
    bool writeSlot(unsigned i,const string& bytes){
        Record r;
        return r.decode(bytes)&&r.encode()==bytes&&(r.seq&1)==i&&r.number==number&&r.id==operation&&
            r.source==source&&(r.action!=mu::Action::Put||supportsPut)&&proven(r)&&
             (r.action!=mu::Action::Put||publishShape(r))&&worker().append(bytes);
    }
    bool sameMedium(const string& src,const string& previous,const string& current,const string& id){
        medium::Binding b;
        return current==mount&&previous!=mount&&source==src&&worker().inspect(b)&&b.valid()&&
            b.medium==card.cid&&b.source==card.source&&
            revision::hex(b.originMount.data(),b.originMount.size())==previous&&
            revision::hex(b.operation.data(),b.operation.size())==id&&pin();
    }
    bool clean(){
        Record r;return parents()&&sealed(r)&&privateTree(mu::detail::terminal(r.phase)?string{}:r.id,nullptr,nullptr,r.action==mu::Action::Put);
    }
    bool select(unsigned n,const string& id){
        if(!pin()||!n||n>999999||(!id.empty()&&!pf::hex(id,32)))return false;
        number=n;operation=id;
        return true;
    }
    string randomId(){
        if(!pin())return {};
        const auto id=io.newId();
        return id==Id{}||!pin()?string{}:revision::hex(id.data(),id.size());
    }
    string name(int role){return role>=0&&role<mu::Count?pf::names(number)[role]:string{};}
    bool stat(int role,mu::Fact& out){
        out={};
        if(!number||role<0||role>=3*mu::Count||!pin())return false;
        if(role>=2*mu::Count){
            if constexpr(!supportsPut)return true;
            const auto i=role-2*mu::Count;
            if(i!=mu::Edit&&i!=mu::Meta)return true;
            return !operation.empty()&&file(stage(operation,i),pf::limit(i),out);
        }
        if(role>=mu::Count)return !operation.empty()&&file(backup(operation,role-mu::Count),pf::limit(role-mu::Count),out);
        return file(string(revision::directory)+name(role),pf::limit(role),out);
    }
    // Reader facade for the already-reviewed complete album scan.
    template<class Consumer> bool list(Consumer cb){return listAt(album,cb);}
    bool text(const string& path,uint64_t limit,string& out){return pin()&&io.text(path,limit,out)&&pin();}
    pf::Lookup fact(const string& path,uint64_t limit,mu::Fact& out){
        if(!pin())return pf::Lookup::Error;
        auto rc=io.fact(path,limit,out);
        return pin()?rc:pf::Lookup::Error;
    }
    bool consistent(){
        pf::Result checked;
        const auto c=pf::scan(*this,source,number,checked);
        // Missing original is safe to pass through only when no other role
        // exists. Core reports NOT_FOUND; no plan is created.
        return c==mu::Code::Ok||c==mu::Code::NotFound;
    }
    bool proven(const Record& r){
        if(!parents())return false;
        if(!r.seq)return r.phase==mu::Phase::Idle&&albumClean()&&privateTree({});
        if(r.source!=source||(r.action==mu::Action::Put&&!supportsPut))return false;
        pf::Result live;
        pf::RecoveryTree tree;
        if(pf::observe(*this,source,r.number,live)!=mu::Code::Ok||
           !privateTree(r.id,&tree.backup,&tree.stage,r.action==mu::Action::Put))return false;
        tree.live=std::move(live.facts);tree.scratch_owner=r.id;
        return pin()&&pf::prove(r,tree);
    }
    bool publishShape(const Record& r){
        if(r.action!=mu::Action::Put||!supportsPut)return false;
        if(r.phase!=mu::Phase::Receiving&&r.phase!=mu::Phase::Ready&&r.phase!=mu::Phase::Applying)return true;
        pf::Result live;pf::RecoveryTree tree;
        if(pf::observe(*this,source,r.number,live)!=mu::Code::Ok||
           !privateTree(r.id,&tree.backup,&tree.stage,true)||live.facts!=r.before||tree.backup!=mu::Group{})return false;
        if(r.phase==mu::Phase::Receiving)return tree.stage==mu::Group{};
        for(int i=0;i<mu::Count;++i){
            const bool put=(i==mu::Edit||i==mu::Meta)&&(r.phase==mu::Phase::Ready||r.before[i]!=r.after[i]);
            if(tree.stage[i]!=(put?r.after[i]:mu::Fact{}))return false;
        }
        return true;
    }
    bool putMove(const Record& r,int from,int to){
        if(!supportsPut||from<0||to<0||from>=3*mu::Count||to>=3*mu::Count||from%mu::Count!=to%mu::Count)return false;
        const auto i=from%mu::Count, a=from/mu::Count,b=to/mu::Count;
        if(i==mu::Original||i==mu::OriginalDate||r.before[i]==r.after[i]||a==b||
           (a!=0&&b!=0)||((a==2||b==2)&&(i!=mu::Edit&&i!=mu::Meta))||
           !privateTree(operation,nullptr,nullptr,true)||!proven(r))return false;
        const mu::Fact expected=(a==1||b==1)?r.before[i]:r.after[i];
        mu::Fact actual,dest,check;
        if(!expected||!stat(from,actual)||actual!=expected||!stat(to,dest)||dest)return false;
        const auto path=[&](int bank){return bank==0?string(revision::directory)+name(i):bank==1?backup(operation,i):stage(operation,i);};
        return pin()&&io.renameSync(path(a),path(b))&&pin()&&stat(from,dest)&&!dest&&stat(to,check)&&check==expected;
    }
    bool move(int from,int to){
        if constexpr(supportsPut){
            Record r;if(!sealed(r)||r.number!=number||r.id!=operation||r.phase!=mu::Phase::Applying)return false;
            if(r.action==mu::Action::Put)return putMove(r,from,to);
        }
        if(from<0||from>=2*mu::Count||to<0||to>=2*mu::Count||
           (from<mu::Count)==(to<mu::Count)||from%mu::Count!=to%mu::Count)return false;
        const int i=from%mu::Count;
        Record r;
        if(!sealed(r)||r.number!=number||r.id!=operation||r.phase!=mu::Phase::Applying||
           !r.before[i]||r.before[i]==r.after[i]||!privateTree(operation))return false;
        mu::Fact a,b,check;
        if(!stat(from,a)||!stat(to,b)||a!=r.before[i]||b)return false;
        const string visible=string(revision::directory)+name(i),hidden=backup(operation,i);
        return pin()&&io.renameSync(from<mu::Count?visible:hidden,to<mu::Count?visible:hidden)&&pin()&&
            stat(from,b)&&!b&&stat(to,check)&&check==a;
    }
    bool drop(int role){
        if constexpr(supportsPut){
            Record r;if(!sealed(r)||r.number!=number||r.id!=operation)return false;
            if(r.action==mu::Action::Put){
                if(role<mu::Count||role>=3*mu::Count)return false;
                const int i=role%mu::Count;
                if(i==mu::Original||i==mu::OriginalDate||!privateTree(operation,nullptr,nullptr,true))return false;
                const bool staged=role>=2*mu::Count;
                mu::Fact f;
                if(!stat(role,f)||!f)return false;
                if(staged){
                    if(i!=mu::Edit&&i!=mu::Meta)return false;
                    if(r.phase!=mu::Phase::Receiving&&r.phase!=mu::Phase::Ready&&r.phase!=mu::Phase::Applying)return false;
                    if(r.phase!=mu::Phase::Receiving&&f!=r.after[i])return false;
                    if(!proven(r))return false;
                    if(r.phase==mu::Phase::Applying){
                        pf::Result live;mu::Group backups;
                        if(pf::observe(*this,source,r.number,live)!=mu::Code::Ok||live.facts!=r.before||
                           !privateTree(operation,&backups,nullptr,true)||backups!=mu::Group{})return false;
                    }
                }else if(r.phase!=mu::Phase::Committed||r.before[i]==r.after[i]||f!=r.before[i]||!proven(r))return false;
                return pin()&&io.unlinkSync(staged?stage(operation,i):backup(operation,i))&&pin()&&stat(role,f)&&!f;
            }
        }
        if(role<mu::Count||role>=2*mu::Count)return false;
        const int i=role-mu::Count;
        Record r;mu::Fact f;
        return sealed(r)&&r.number==number&&r.id==operation&&r.phase==mu::Phase::Committed&&
            r.before[i]&&r.before[i]!=r.after[i]&&privateTree(operation)&&stat(role,f)&&f==r.before[i]&&
            pin()&&io.unlinkSync(backup(operation,i))&&pin()&&stat(role,f)&&!f;
    }
    bool append(int role,size_t pos,const string& bytes){
        if constexpr(!supportsPut)return false;else{
            Record r;if(!sealed(r)||r.action!=mu::Action::Put||r.phase!=mu::Phase::Receiving||r.number!=number||r.id!=operation||
                       !privateTree(operation,nullptr,nullptr,true)||bytes.empty())return false;
            const auto i=role-2*mu::Count;
            if(i==mu::Edit){
                if(bytes.size()>mu::PutChunkFast||pos>r.after[i].size||bytes.size()>r.after[i].size-pos)return false;
                return pin()&&io.appendStage(stage(operation,i),pos,bytes,r.after[i].size)&&pin();
            }
            if(i!=mu::Meta||pos||bytes.size()>pf::limit(mu::Meta))return false;
            mu::Fact jpeg;if(!stat(mu::staged(mu::Edit),jpeg)||jpeg!=r.after[mu::Edit])return false;
            const string expected="{\"version\":1,\"source_id\":\""+source+"\",\"number\":"+std::to_string(number)+
                ",\"original_sha256\":\""+r.before[mu::Original].sha+"\",\"edit_sha256\":\""+jpeg.sha+"\",\"recipe\":null}";
            return bytes==expected&&pin()&&io.appendStage(stage(operation,i),0,bytes,pf::limit(mu::Meta))&&pin();
        }
    }
    bool equal(int role,size_t pos,const string& bytes){
        if constexpr(!supportsPut)return false;else{
            Record r;if(role!=mu::staged(mu::Edit)||!sealed(r)||r.action!=mu::Action::Put||
               (r.phase!=mu::Phase::Receiving&&r.phase!=mu::Phase::Ready)||r.number!=number||r.id!=operation||
               bytes.empty()||bytes.size()>mu::PutChunkFast||pos>r.after[mu::Edit].size||bytes.size()>r.after[mu::Edit].size-pos)return false;
            return pin()&&io.equalStage(stage(operation,mu::Edit),pos,bytes,r.after[mu::Edit].size)&&pin();
        }
    }
    bool jpeg(int role){
        if constexpr(!supportsPut)return false;else{
            Record r;mu::Fact f;
            return role==mu::staged(mu::Edit)&&sealed(r)&&r.action==mu::Action::Put&&r.phase==mu::Phase::Receiving&&
                r.number==number&&r.id==operation&&stat(role,f)&&f==r.after[mu::Edit]&&pin()&&
                io.jpegStage(stage(operation,mu::Edit),f.size)&&pin();
        }
    }
    bool recipe(const string&){return false;} // rendered JPEG only; no client-supplied recipe
};
} // namespace mylo::delete_storage
#pragma once
// Host-only maintenance experiment. No production port, public command or SD write.
// The trusted store and atomic selector below are assumptions, not CP01 guarantees.
#include "medium_fixture.hpp"
#include <optional>

namespace orphan_lab {
struct Archive {
    uint64_t epoch;
    Byte mount;
    Image before;
    string first;
};

// A fixture for a trusted backup made BEFORE bind. Never derive one from an
// interrupted disk. Copying full synthetic data is intentional on the host.
struct CapturingDisk:Disk<3> {
    std::optional<Archive>& archive;
    CapturingDisk(Rig& r,std::optional<Archive>& a):Disk<3>(r,2),archive(a){}
    bool writeSlot(unsigned i,const string& bytes){
        if(!archive)archive=Archive{1,2,rig.img,bytes};
        return Disk<3>::writeSlot(i,bytes);
    }
};

inline bool stable(const Image& image,Byte mount){
    Rig tmp;tmp.img=image;
    Disk<3> d(tmp,mount);
    return d.boot()==State::Sealed&&tmp.img==image&&!tmp.meter.writes();
}

// Reconstruct only in scratch RAM. The copy is never installed, and no Core
// command, edit, delete, abort or release is replayed on the actual medium.
inline bool matches(const Archive& a,const Image& stopped){
    Record first;
    if(!a.mount||!first.decode(a.first)||first.encode()!=a.first||
       !journal_detail::start(first)||!(a.before.sd==stopped.sd)||
       !stable(a.before,a.mount))return false;
    Rig check;check.img=stopped;
    Disk<3> d(check,3);
    State observed{};
    if(!d.lock()||d.worker().reconcile(observed)!=State::OrphanedBound||
       check.meter.writes())return false;
    d.unlock();
    Rig shadow;shadow.img=a.before;
    Disk<3> test(shadow,a.mount);
    if(!test.lock()||!test.proven(first))return false;
    bool seen=false;
    shadow.hook=[&](Rig& r,const string&){
        if(!r.meter.mut&&r.meter.mb==1&&r.img==stopped)seen=true;
        return true;
    };
    // Only the legal BIND -> first publication path from this backup may
    // contain the blocked state, including both CP keys and the spare.
    return test.writeSlot(unsigned(first.seq&1),a.first)&&seen;
}

enum class Outcome { Blocked, Switched, Already, Uncertain };
struct Bank { Nv nv;Witness witness; };
inline bool same(const Bank& b,const Image& i){return b.nv==i.nv&&b.witness==i.oracle;}

// One service case per vault. The SD is shared and never replaced. The active
// bank is selected exclusively by an external, non-rewindable epoch. All
// subsequent users must discard old handles and mount in the selected epoch.
class Vault {
    const std::optional<Archive> archive;
    const Image evidence;
    const uint64_t initial;
    Bank old,spare{};
    uint64_t selected;
    bool copied=false;
public:
    Medium card;
    bool exclusive=true,authority=true;
    explicit Vault(const std::optional<Archive>& a,const Image& stopped,uint64_t epoch=1)
        :archive(a),evidence(stopped),initial(epoch),old{stopped.nv,stopped.oracle},
         selected(epoch),card(stopped.sd){}
    uint64_t epoch()const{return selected;}
    bool preserved()const{return same(old,evidence)&&card==evidence.sd;}
    Image current()const{
        const auto& b=selected==initial?old:spare;
        return {card,b.nv,b.witness};
    }
    template<class Hook> Outcome service(uint64_t approvedEpoch,bool approved,Hook hook){
        auto pinned=[&]{return exclusive&&authority&&preserved();};
        if(!approved||!archive||!initial||initial==UINT64_MAX||approvedEpoch!=initial||
           archive->epoch!=initial||!pinned())return Outcome::Blocked;
        const auto& a=*archive;
        if(selected!=initial)
            return selected==initial+1&&current()==a.before&&stable(current(),4)
                ?Outcome::Already:Outcome::Blocked;
        if(!matches(a,evidence)||!pinned())return Outcome::Blocked;
        // The immutable diagnostic evidence and separate backup must survive
        // even if power is lost while staging the spare device-side bank.
        for(unsigned i=0;i<3;i++){
            if(!pinned())return Outcome::Blocked;
            spare.nv.keys[i]=a.before.nv.keys[i];hook();
        }
        for(unsigned i=0;i<2;i++){
            if(!pinned())return Outcome::Blocked;
            spare.nv.mb[i]=a.before.nv.mb[i];hook();
        }
        if(!pinned())return Outcome::Blocked;
        spare.witness=a.before.oracle;copied=true;hook();
        if(!copied||!pinned()||!same(spare,a.before)||!stable({card,spare.nv,spare.witness},4))
            return Outcome::Blocked;
        hook();
        if(!pinned()||selected!=initial||!same(spare,a.before))return Outcome::Blocked;
        // Model a single durable compare-and-switch under the exclusive lease.
        selected=initial+1;hook();
        if(!pinned()||!(current()==a.before))return Outcome::Uncertain;
        return Outcome::Switched;
    }
    void damageSpare(){spare.nv.keys[1][0]^=1;}
};
}

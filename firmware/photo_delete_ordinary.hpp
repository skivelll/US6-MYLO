#pragma once
#include "photo_delete_managed_backend.hpp"
#include "mylo/ordinary_journal.hpp"

// Explicit ORDINARY consumer-camera port only. Board stock DeniedBackend stays
// the product. User must switch off before removing SD. No guarantee against
// instantaneous live replacement or coherent full-MCU flash rollback.
// Under this narrower model, driver revokes forever for the boot after any
// observed media/bus/descriptor error; stale descriptor close must fail at
// diskio, not just at an application lock.
namespace mylo::ordinary_delete {
namespace sd=delete_storage;
namespace vol=medium::volume;
namespace board=delete_board;
namespace life=volume_lifecycle;

// Separate, explicitly provisioned NVS partition (not in stock layout).
// This is never initialized/erased/created here; default Arduino NVS auto-erase
// cannot be used for a deletion journal. Partition and namespace absent => deny.
struct PartitionNvs {
    static constexpr bool poisonOnError=true;
    static constexpr const char* name="mylo_sd_journal";
    static esp_err_t open(nvs_open_mode_t mode,nvs_handle_t* n){
        return nvs_open_from_partition(name,"mylo_mut",mode,n);
    }
    static esp_err_t stats(nvs_stats_t* s){return nvs_get_stats(name,s);}
};
template<class Nv=PartitionNvs> class NvsRecord {
    static constexpr const char* key="ord_authority";
public:
    bool read(JournalBytes& b){
        nvs_handle_t h{};
        if(Nv::open(NVS_READONLY,&h)!=ESP_OK)return false;
        size_t n=b.size();const auto rc=nvs_get_blob(h,key,b.data(),&n);
        nvs_close(h);return rc==ESP_OK&&n==b.size();
    }
    bool captureHeadroom(){
        nvs_stats_t s{};
        return Nv::stats(&s)==ESP_OK&&s.total_entries>=384&&
            s.free_entries>=256&&s.free_entries<=s.total_entries;
    }
    bool write(const JournalBytes& b){
        JournalBytes old{};
        // A missing record is never a grant to initialize anything.
        if(!read(old))return false;
        nvs_handle_t h{};
        if(Nv::open(NVS_READWRITE,&h)!=ESP_OK)return false;
        const bool ok=nvs_set_blob(h,key,b.data(),b.size())==ESP_OK&&nvs_commit(h)==ESP_OK;
        nvs_close(h);JournalBytes got{};return ok&&read(got)&&got==b;
    }
};
struct Observation {
    medium::Id source{};
    medium::Digest cid{};
    uint64_t generation=0;
    unsigned drive=UINT32_MAX;
    bool valid()const{return source!=medium::Id{}&&cid!=medium::Digest{}&&generation&&drive<=9;}
    bool operator==(const Observation& b)const{return source==b.source&&cid==b.cid&&generation==b.generation&&drive==b.drive;}
};
enum class Lease { None, Internal, ExternalRead, ExternalWrite };

// Driver supplies actual diskio boundary, including per-command inspection,
// sticky no-remount/descriptor rejection and a checked SD-ready observation.
// It grants admission only after separate physical acceptance for ORDINARY
// mode; no compile flag or wire caller can qualify it. One worker only.
// The journal is an explicitly scoped MCU witness against SD-side divergence,
// NOT an independent CP01 witness under the original full-flash threat model.
template<class Driver,class Store> class Authority {
    Driver& driver;
    Store& backing;
    Journal<Store> journal;
    Observation physical{};
    vol::MediumId card{};
    uint64_t epoch=0,pendingEpoch=0;
    Lease held=Lease::None;
    bool failed=false,factorySession=false;
    bool fault(){failed=true;held=Lease::None;pendingEpoch=0;driver.revoke();return false;}
    bool live(){
        if(failed||!driver.onWorker()||!driver.ordinaryQualified()||!physical.valid()||
           !driver.sameMedium(physical)||!journal.healthy())return fault();
        return true;
    }
    bool binding(const vol::MediumId& c,uint64_t e){
        return c==card&&e==epoch&&c.valid()&&live();
    }
    bool setup(unsigned d,board::MountEvidence& ev,bool factory){
        ev={};
        if(failed||held!=Lease::None||!driver.onWorker()||!driver.ordinaryQualified()||
           (factory&&!driver.factoryAllowed())||d>9)return false;
        Observation now;
        if(!driver.observe(d,now)||!now.valid()||now.drive!=d||
           (physical.valid()&&!(physical==now)))return fault();
        if(!journal.bind(now.source,now.cid,factory))return fault();
        JournalRecord r;
        if(!journal.read(r))return fault();
        medium::Id boot=card.boot,mount{};
        if(boot==medium::Id{})boot=driver.freshId();
        mount=driver.freshId();
        if(boot==medium::Id{}||mount==medium::Id{}||mount==boot||mount==card.mount)return fault();
        physical=now;card={boot,mount,now.source,now.cid};epoch=r.stamp.epoch;factorySession=factory;
        if(!live())return false;
        ev={card,epoch};return true;
    }
    bool acquire(const vol::MediumId& c,uint64_t e,Lease mode){
        if(held!=Lease::None||!binding(c,e))return false;
        if(!driver.acquire(physical,mode))return fault();
        held=mode;
        if(!driver.held(physical,mode))return fault();
        return true;
    }
    void release(){
        if(held==Lease::None)return;
        if(pendingEpoch||!live()||!driver.held(physical,held)){fault();return;}
        const auto old=held;held=Lease::None;
        if(!driver.release(physical,old)||!live())fault();
    }
public:
    static constexpr bool ordinaryAssurance=true;
    Authority(Driver& d,Store& s):driver(d),backing(s),journal(s){}
    Authority(const Authority&)=delete;Authority& operator=(const Authority&)=delete;
    // Not strict physical pinning: only the accepted ordinary no-hot-removal
    // software descriptor fence (sticky driver poison until cold boot).
    bool descriptorFenceQualified() const{return !failed&&driver.ordinaryQualified();}
    bool observeMount(unsigned d,board::MountEvidence& ev){return setup(d,ev,false);}
    // Separate, never wire-accessible sacrificial enrollment. Caller supplies
    // an already explicitly armed virgin record and validated empty private
    // namespace; no automatic provisioning or formatting.
    bool prepareFactory(unsigned d,board::MountEvidence& ev){return setup(d,ev,true);}
    bool finishFactory(){
        JournalRecord r;
        if(!factorySession||held!=Lease::None||!live()||!journal.read(r)||r.factory||
           r.witness.serial<2)return fault();
        factorySession=false;return true;
    }
    bool legacyQualified(const vol::MediumId& c,uint64_t e){return !factorySession&&binding(c,e);}
    bool qualified(const vol::MediumId& c,uint64_t e,BYTE d){return d==physical.drive&&binding(c,e);}
    bool enter(const vol::MediumId& c,uint64_t e,BYTE d){
        return qualified(c,e,d)&&acquire(c,e,Lease::Internal);
    }
    bool pinned(const vol::MediumId& c,uint64_t e){
        if(held!=Lease::Internal||!binding(c,e))return false;
        return driver.held(physical,held)||fault();
    }
    void leave(const vol::MediumId& c,uint64_t e){if(c==card&&e==epoch)release();else fault();}
    void poison(const vol::MediumId&,uint64_t){fault();}
    template<class F> bool one(const vol::MediumId& c,uint64_t e,bool write,F fn){
        if(!pinned(c,e))return false;
        if(!driver.one(physical,write,fn)||!pinned(c,e))return fault();
        return true;
    }
    void yield(){driver.yield();}
    bool durableBarrier(const vol::MediumId& c,uint64_t e,BYTE d,const std::string&,const std::string&){
        // FatFs adapter already verifies f_sync/CTRL_SYNC + readback; actual
        // driver must also confirm ready/status on same observed medium.
        // This is an ordinary SD barrier, not a physical crash-atomic claim.
        return d==physical.drive&&pinned(c,e)&&driver.readyStatus(physical)&&pinned(c,e)?true:fault();
    }
    bool factoryAuthorized(const vol::MediumId& c,uint64_t e){
        return factorySession&&driver.factoryAllowed()&&pinned(c,e);
    }
    bool readWitness(const vol::MediumId& c,rec::Witness& w){
        JournalRecord r;
        if(!pinned(c,epoch)||!journal.read(r))return fault();
        w=r.witness;return true;
    }
    bool cas(const vol::MediumId& c,const rec::Witness& old,const rec::Witness& next){
        return pinned(c,epoch)&&journal.cas(old,next)&&pinned(c,epoch)?true:fault();
    }
    bool reserve(const vol::MediumId& c,uint64_t e,const sd::Record&,uint64_t clusters,uint64_t bytes,const nvs_stats_t& stats){
        // Conservative headroom, not proof of actual NVS GC/power loss. Real
        // partition acceptance must include recovery budget and wear tests.
        return pinned(c,e)&&clusters>=16&&bytes>=512&&stats.free_entries>=256&&stats.total_entries>=384&&stats.free_entries<=stats.total_entries;
    }
    bool read(cat::Stamp& s){
        JournalRecord r;
        if(!live()||!journal.read(r)||(r.stamp.epoch!=epoch&&
           !(pendingEpoch&&held==Lease::ExternalWrite&&r.stamp.epoch==pendingEpoch)))return fault();
        s=r.stamp;return true;
    }
    bool cas(const cat::Stamp& old,const cat::Stamp& next){
        if(pendingEpoch||old.epoch!=epoch||held!=Lease::ExternalWrite||!live()||!driver.held(physical,held)||!backing.captureHeadroom()||!journal.cas(old,next))return fault();
        pendingEpoch=next.epoch;return true; // exact durable allocation must be checked before release.
    }
    bool acquireExternal(const vol::MediumId& c,uint64_t e,life::Scene scene,bool write){
        if(factorySession||(write&&scene!=life::Scene::Local))return false;
        return acquire(c,e,write?Lease::ExternalWrite:Lease::ExternalRead);
    }
    bool externalPinned(const vol::MediumId& c,uint64_t e,bool write){
        const auto mode=write?Lease::ExternalWrite:Lease::ExternalRead;
        return held==mode&&binding(c,e)&&(driver.held(physical,mode)||fault());
    }
    bool changeExternalEpoch(const vol::MediumId& c,uint64_t old,uint64_t next){
        JournalRecord r;
        if(!externalPinned(c,old,true)||old==UINT64_MAX||next!=old+1||
           pendingEpoch!=next||!journal.read(r)||r.stamp.epoch!=next)return fault();
        epoch=next;pendingEpoch=0;return true;
    }
    void releaseExternal(const vol::MediumId& c,uint64_t e,bool write){
        if(externalPinned(c,e,write))release();else fault();
    }
    void revokeAll(){fault();}
};
template<class Driver,class Store,class Nv=PartitionNvs>
using Backend=board::ManagedBackend<Authority<Driver,Store>,Nv,board::Assurance::Ordinary>;
} // namespace mylo::ordinary_delete

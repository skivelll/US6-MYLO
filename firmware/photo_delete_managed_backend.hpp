#pragma once
#include "photo_delete_fatfs.hpp"
#include "photo_delete_runtime.hpp"
#include "mylo/catalog_ownership.hpp"
#include "mylo/registered_probe.hpp"
#include "mylo/volume_lifecycle.hpp"
#include <optional>

// Production integration template: the only place a real Authority is
// used to attach the shared physical Runtime. It cannot itself certify a
// removable SD or create an independent witness on the stock board. A future
// Authority must implement the FatFs authority contract plus the extra methods
// named here. Existing UI reads/captures use scoped external driver leases;
// all lifetimes must be genuinely fenced on the actual driver.
namespace mylo::delete_board {
namespace vol=medium::volume;
namespace vl=volume_lifecycle;
namespace cat=catalog_ownership;
struct MountEvidence {vol::MediumId card{};uint64_t catalogueEpoch=0;};
enum class Assurance { Strict, Ordinary };
template<class Authority,class=void> struct IsOrdinary:std::false_type{};
template<class Authority> struct IsOrdinary<Authority,std::void_t<decltype(Authority::ordinaryAssurance)>>
    :std::bool_constant<Authority::ordinaryAssurance>{};
template<class Authority,class JournalNvs=delete_storage::esp32::DefaultJournalNvs,Assurance assurance=Assurance::Strict> class ManagedBackend {
    static_assert((assurance==Assurance::Ordinary)==IsOrdinary<Authority>::value,
        "An ordinary authority must never claim the strict physical/witness contract");
    using Fat=delete_storage::esp32::FatFs<Authority,JournalNvs>;
    Authority& authority;
    std::optional<Fat> port;
    delete_usb::Runtime<Fat> runtime;
    cat::Allocator<Authority> allocator;
    MountEvidence bound{};
    unsigned drive=UINT32_MAX;
    bool external=false,externalWrite=false,reserved=false,deferredRevoke=false;
    bool verifyAuthority(){
        if(!bound.card.valid())return !runtime.attached()&&!external;
        if(qualifiedForLegacy()&&(!external||
           authority.externalPinned(bound.card,bound.catalogueEpoch,externalWrite)))return true;
        // An external descriptor fence is also required for the mutation
        // engine. No old READY or deferred cleanup survives qualification loss.
        detach();return false;
    }
public:
    explicit ManagedBackend(Authority& a):authority(a),allocator(a){}
    bool attached()const{return runtime.attached();}
    bool qualifiedForLegacy()const{
        return bound.card.valid()&&authority.descriptorFenceQualified()&&
            authority.legacyQualified(bound.card,bound.catalogueEpoch);
    }
    bool beginManaged(unsigned pdrv){
        // Arduino VFSFileImpl::~ invokes close/fclose. The driver MUST
        // reject all stale descriptor I/O after revocation, including automatic
        // destruction of File objects. A sampled CID or lock is insufficient.
        if(external||runtime.attached()||pdrv>9||!authority.descriptorFenceQualified())return false;
        MountEvidence evidence;
        if(!hwtest::registeredCheckpoint("authority_begin")||!authority.observeMount(pdrv,evidence)||!evidence.card.valid()||!evidence.catalogueEpoch||
           !hwtest::registeredCheckpoint("authority_ok")||!allocator.load(evidence.card.source,evidence.card.cid)||
           allocator.stamp().epoch!=evidence.catalogueEpoch||!hwtest::registeredCheckpoint("allocator_ok"))return false;
        // No automatic virgin provisioning, no access grant obtained from wire.
        port.emplace(authority,BYTE(pdrv));
        const auto result=runtime.attach(*port,evidence.card,evidence.catalogueEpoch);
        if(result!=mutations::Code::Ok){port.reset();return false;}
        if(!hwtest::registeredCheckpoint("runtime_attach_ok")){runtime.detach();port.reset();return false;}
        bound=evidence;drive=pdrv;
        if(!qualifiedForLegacy()){detach();return false;}
        return true;
    }
    bool beginExternal(vl::Scene scene,bool write){
        if(!verifyAuthority()||external||!runtime.attached()||
           !authority.acquireExternal(bound.card,bound.catalogueEpoch,scene,write))return false;
        external=true;externalWrite=write;reserved=false;
        if(!externalLive()){endExternal();return false;}
        return true;
    }
    bool externalLive(){return external&&verifyAuthority();}
    void endExternal(){
        if(!verifyAuthority())return;
        if(external)authority.releaseExternal(bound.card,bound.catalogueEpoch,externalWrite);
        external=externalWrite=false;
        if(!verifyAuthority())return;
        if(deferredRevoke){deferredRevoke=false;if(runtime.set_session(0)!=mutations::Code::Ok)detach();}
    }
    unsigned reserveCapture(unsigned highest){
        if(!externalWrite||reserved||!externalLive())return 0;
        reserved=true;unsigned id=0;
        const auto old=bound.catalogueEpoch;
        if(!allocator.reserve(highest,id))return 0;
        if(!authority.changeExternalEpoch(bound.card,old,allocator.stamp().epoch))return 0;
        bound.catalogueEpoch=allocator.stamp().epoch;
        // Every external durable allocation invalidates all prior selection
        // revisions and closes the old runtime. No delete plan coexists.
        runtime.detach();
        return externalLive()?id:0;
    }
    bool allowManagedRoot(){return externalWrite&&reserved&&externalLive()&&!runtime.attached();}
    medium::Id managedCaptureSource()const{
        return bound.card.valid()&&allocator.ready()&&allocator.stamp().source==bound.card.source?
            bound.card.source:medium::Id{};
    }
    bool finishCapture(unsigned id,bool good){
        const auto d=drive;
        const bool ok=!external&&reserved&&id&&allocator.stamp().highwater==id&&good;
        // Even a refused/uncertain capture may have consumed an id or written
        // legacy residue. The next boot must classify; never try to repair here.
        runtime.detach();port.reset();reserved=false;bound={};drive=UINT32_MAX;
        return ok&&beginManaged(d);
    }
    void detach(){
        authority.revokeAll();runtime.detach();port.reset();
        bound={};drive=UINT32_MAX;external=externalWrite=reserved=deferredRevoke=false;
    }
    mutations::Code set_session(uint64_t owner){
        if(!verifyAuthority())return mutations::Code::Recovery;
        if(external){
            if(!owner){deferredRevoke=true;return mutations::Code::Ok;}
            return mutations::Code::Busy;
        }
        return runtime.set_session(owner);
    }
    mutations::Code poll(){
        if(!verifyAuthority())return mutations::Code::Recovery;
        return external?mutations::Code::Busy:runtime.poll();
    }
    std::string request(uint64_t owner,std::string_view bytes){
        if(!verifyAuthority())return delete_usb::protocol::failure(mutations::Code::Recovery);
        if(external)return delete_usb::protocol::failure(mutations::Code::Busy);
        return runtime.request(owner,bytes);
    }
};
} // namespace mylo::delete_board
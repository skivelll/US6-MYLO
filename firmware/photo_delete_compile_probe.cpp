// Type/link-check ESP32 bindings; never linked as a runnable storage authority.
// The shared board dispatcher is linked with DeniedBackend, never this rejecting probe.
#include "photo_delete_fatfs.hpp"
#include "photo_delete_runtime.hpp"
#include "photo_delete_managed_backend.hpp"
#include "photo_delete_board.hpp"
#include "photo_delete_ordinary.hpp"
namespace {
namespace sd=mylo::delete_storage;
namespace vol=mylo::medium::volume;
namespace rec=mylo::medium::recovery;
struct NoBoardAuthority {
    bool qualified(const vol::MediumId&,uint64_t,BYTE){return false;}
    bool enter(const vol::MediumId&,uint64_t,BYTE){return false;}
    bool pinned(const vol::MediumId&,uint64_t){return false;}
    void leave(const vol::MediumId&,uint64_t){}
    void poison(const vol::MediumId&,uint64_t){}
    void yield(){}
    bool durableBarrier(const vol::MediumId&,uint64_t,BYTE,const std::string&,const std::string&){return false;}
    template<class F> bool one(const vol::MediumId&,uint64_t,bool,F){return false;}
    bool factoryAuthorized(const vol::MediumId&,uint64_t){return false;}
    bool readWitness(const vol::MediumId&,rec::Witness&){return false;}
    bool cas(const vol::MediumId&,const rec::Witness&,const rec::Witness&){return false;}
    bool reserve(const vol::MediumId&,uint64_t,const sd::Record&,uint64_t,uint64_t,const nvs_stats_t&){return false;}
    bool descriptorFenceQualified() const{return false;}
    bool legacyQualified(const vol::MediumId&,uint64_t){return false;}
    bool observeMount(unsigned,mylo::delete_board::MountEvidence&){return false;}
    bool read(mylo::catalog_ownership::Stamp&){return false;}
    bool cas(const mylo::catalog_ownership::Stamp&,const mylo::catalog_ownership::Stamp&){return false;}
    bool acquireExternal(const vol::MediumId&,uint64_t,mylo::volume_lifecycle::Scene,bool){return false;}
    bool externalPinned(const vol::MediumId&,uint64_t,bool){return false;}
    bool changeExternalEpoch(const vol::MediumId&,uint64_t,uint64_t){return false;}
    void releaseExternal(const vol::MediumId&,uint64_t,bool){}
    void revokeAll(){}

};
using Fat=sd::esp32::FatFs<NoBoardAuthority>;
using Disk=sd::Storage<Fat>;
}
template class mylo::delete_storage::esp32::FatFs<NoBoardAuthority>;
template class mylo::delete_storage::Storage<Fat>;
template class mylo::mutations::PhotoService<Disk>;
template class mylo::delete_usb::ServiceAccess<Disk>;
template class mylo::delete_usb::Port<mylo::delete_usb::ServiceAccess<Disk>>;
template class mylo::delete_usb::Runtime<Fat>;

template class mylo::delete_board::ManagedBackend<NoBoardAuthority>;

// Ordinary model is typechecked against ESP32 SDK with an unqualified driver.
// No activated authority, provisioning hook or partition change in this image.
namespace {
namespace ordinary=mylo::ordinary_delete;
struct NoOrdinaryDriver {
    bool onWorker()const{return false;}
    bool ordinaryQualified()const{return false;}
    bool factoryAllowed()const{return false;}
    mylo::medium::Id freshId(){return {};}
    bool observe(unsigned,ordinary::Observation&){return false;}
    bool sameMedium(const ordinary::Observation&){return false;}
    bool acquire(const ordinary::Observation&,ordinary::Lease){return false;}
    bool held(const ordinary::Observation&,ordinary::Lease){return false;}
    template<class F> bool one(const ordinary::Observation&,bool,F){return false;}
    bool readyStatus(const ordinary::Observation&){return false;}
    bool release(const ordinary::Observation&,ordinary::Lease){return false;}
    void revoke(){}
    void yield(){}
};
using OrdinaryStore=ordinary::NvsRecord<>;
using OrdinaryAuth=ordinary::Authority<NoOrdinaryDriver,OrdinaryStore>;
using OrdinaryFat=sd::esp32::FatFs<OrdinaryAuth,ordinary::PartitionNvs>;
}
template class mylo::ordinary_delete::NvsRecord<>;
template class mylo::delete_storage::esp32::FatFs<OrdinaryAuth,mylo::ordinary_delete::PartitionNvs>;
template class mylo::delete_storage::Storage<OrdinaryFat>;
template class mylo::delete_usb::Runtime<OrdinaryFat>;
template class mylo::delete_board::ManagedBackend<OrdinaryAuth,mylo::ordinary_delete::PartitionNvs,mylo::delete_board::Assurance::Ordinary>;

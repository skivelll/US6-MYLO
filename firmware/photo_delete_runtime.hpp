#pragma once
#include "photo_delete_usb.hpp"
#include "mylo/photo_delete_storage.hpp"
#include <optional>

// One instance on the sole serialized storage worker. This is the wiring
// adapter for pc_session.inc's existing request/set_session/poll calls.
// No raw USB entry, no provision command, no default physical instance.
//
// Board order: qualify/lock the actual medium and external witness, then
// attach() before any mkdir/restore/index/other FAT client; admit catalogue
// only after reconciliation. Rotate mount and detach on loss/sleep/MSC.
// Worker deadline and physical eligibility belong to VolumePort's authority.
namespace mylo::delete_usb {
template<class VolumePort> class Runtime {
    using Store=delete_storage::Storage<VolumePort>;
    struct Selected {
        Store storage;
        mutations::PhotoService<Store> service;
        ServiceAccess<Store> access;
        Port<ServiceAccess<Store>> wire;
        Selected(VolumePort& p,const medium::volume::MediumId& card,uint64_t epoch)
            :storage(p,card,epoch),service(storage),access(service),wire(access){}
    };
    Unavailable unavailable;
    Port<Unavailable> fallback{unavailable};
    std::optional<Selected> active;
    medium::volume::MediumId last{};
public:
    Runtime()=default;
    Runtime(const Runtime&)=delete;
    Runtime& operator=(const Runtime&)=delete;
    // May reconcile an already-authorized interrupted transaction. No wire
    // request can attach a volume. Factory provisioning is not this method.
    Code attach(VolumePort& p,const medium::volume::MediumId& card,uint64_t epoch){
        if(active)return Code::Busy;
        if(!card.valid()||(last.valid()&&last.boot==card.boot&&last.mount==card.mount))return Code::WrongCard;
        last=card;
        fallback.set_session(0);
        active.emplace(p,card,epoch);
        const auto result=active->service.start();
        if(result!=Code::Ok)active.reset();
        return result;
    }
    bool attached()const{return active.has_value();}
    void detach(){
        // Without pinning there must be no final packet, cleanup or FAT I/O.
        // Destroy only volatile authority. Durable state is reconciled on attach.
        active.reset();fallback.set_session(0);
    }
    Code set_session(uint64_t owner){
        return active?active->wire.set_session(owner):fallback.set_session(owner);
    }
    Code poll(){return active?active->wire.poll():fallback.poll();}
    string request(uint64_t owner,string_view bytes){
        return active?active->wire.request(owner,bytes):fallback.request(owner,bytes);
    }
};
} // namespace mylo::delete_usb
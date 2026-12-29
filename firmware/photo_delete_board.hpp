#pragma once
#include "photo_delete_dispatch.hpp"
#include "photo_delete_runtime.hpp"
#include "mylo/volume_lifecycle.hpp"
#include "mylo/catalog_ownership.hpp"

// Board-facing seam. The current stock board cannot provide continuously
// pinned media + an independently witnessed store. Its actual implementation
// below has no authority and no way to attach a mutation session. The
// BoardServices/Dispatcher can instead be instantiated with a future
// independently qualified backend; that backend owns the real credential and
// scoped driver lease, never an HTTP/CDC caller or an application boolean.
namespace mylo::delete_board {
namespace vl=volume_lifecycle;
namespace ds=delete_dispatch;
using mutations::Code;
struct DeniedBackend {
    delete_usb::Unavailable unavailable;
    delete_usb::Port<delete_usb::Unavailable> runtime{unavailable};
    bool attached()const{return false;}
    void detach(){runtime.set_session(0);}
    Code set_session(uint64_t owner){return runtime.set_session(owner);}
    Code poll(){return Code::Ok;}
    std::string request(uint64_t owner,std::string_view bytes){return runtime.request(owner,bytes);}
    bool beginManaged(unsigned){return false;}
    bool beginExternal(vl::Scene,bool){return false;}
    bool externalLive(){return false;}
    void endExternal(){}
    unsigned reserveCapture(unsigned){return 0;}
    bool finishCapture(unsigned,bool){return false;}
    bool allowManagedRoot(){return false;}
    medium::Id managedCaptureSource()const{return {};}
    bool qualifiedForLegacy()const{return false;}
};

template<class Backend,class Signals> class BoardServices {
    Backend& backend;
    Signals& signal;
    vl::Gate ownership;
    unsigned depth=0, captureId=0;
    bool managedLease=false, captureReserved=false;
    void quarantine(){
        dispatcher.mediumLost();ownership.detach();signal.storageUncertain();
    }
    void release(){
        if(!depth)return;
        if(--depth)return;
        if(managedLease){
            backend.endExternal();
            if(!backend.attached()||!backend.qualifiedForLegacy()){
                quarantine();
            }
        }
        managedLease=false;
    }
    bool readyFor(vl::Scene s)const{
        switch(s){
        case vl::Scene::Local:return ownership.localRead();
        case vl::Scene::Pc:return ownership.pcRead();
        case vl::Scene::Wifi:return ownership.wifiRead();
        default:return false;
        }
    }
public:
    ds::Dispatcher<Backend,Signals> dispatcher;
    BoardServices(Backend& b,Signals& s):backend(b),signal(s),dispatcher(b,s){}
    BoardServices(const BoardServices&)=delete;
    BoardServices& operator=(const BoardServices&)=delete;
    class Lease {
        BoardServices* owner=nullptr;
    public:
        Lease()=default;
        Lease(BoardServices& b,vl::Scene scene){acquire(b,scene);}
        ~Lease(){reset();}
        Lease(const Lease&)=delete;Lease& operator=(const Lease&)=delete;
        bool acquire(BoardServices& b,vl::Scene scene){
            if(owner||!b.acquire(scene))return false;
            owner=&b;return true;
        }
        explicit operator bool()const{return owner!=nullptr;}
        bool live()const{return owner&&owner->live();}
        void reset(){if(owner){auto* prior=owner;owner=nullptr;prior->release();}}
    };
    bool acquire(vl::Scene s){
        if(!signal.onWorker()||!readyFor(s)||depth==UINT32_MAX)return false;
        if(depth){if(ownership.current()!=s||!live())return false;++depth;return true;}
        if(ownership.state()==vl::Boot::ManagedReady){
            if(!backend.qualifiedForLegacy()){quarantine();return false;}
            if(!backend.beginExternal(s,false)){
                if(!backend.attached()||!backend.qualifiedForLegacy())quarantine();
                return false;
            }
            managedLease=true;
            if(!backend.externalLive()){backend.endExternal();managedLease=false;quarantine();return false;}
        }
        depth=1;return true;
    }
    bool live(){
        return signal.onWorker()&&depth&&(!managedLease||backend.externalLive());
    }
    vl::Boot observe(bool mounted,vl::Root root){
        if(!signal.onWorker())return vl::Boot::Blocked;
        return ownership.observe(mounted,root);
    }
    bool restoreLegacy()const{return signal.onWorker()&&ownership.restoreLegacy();}
    bool finishLegacy(bool ok){return signal.onWorker()&&ownership.finishLegacy(ok);}
    bool beginManaged(unsigned pdrv){
        if(!signal.onWorker()||ownership.state()!=vl::Boot::ManagedProbe)return false;
        // A provider returns true only after actual mount/witness/Core
        // reconciliation. There is deliberately no filesystem creation here.
        const bool ok=backend.beginManaged(pdrv)&&backend.attached()&&backend.qualifiedForLegacy();
        if(!ok)dispatcher.mediumLost();
        return ownership.admitManaged(ok);
    }
    vl::Boot state()const{return ownership.state();}
    bool readAllowed(vl::Scene s)const{
        return signal.onWorker()&&readyFor(s)&&
            (ownership.state()!=vl::Boot::ManagedReady||backend.qualifiedForLegacy());
    }
    bool enter(vl::Scene s,bool drained){
        return signal.onWorker()&&ownership.enter(s,drained&&depth==0);
    }
    bool exit(bool drained){return signal.onWorker()&&ownership.exit(drained&&depth==0);}
    bool rawAllowed()const{return signal.onWorker()&&ownership.rawAllowed();}
    bool canDetach(bool drained)const{return signal.onWorker()&&ownership.canDetach(drained&&depth==0);}
    void detach(){
        if(!signal.onWorker())return;
        dispatcher.mediumLost();ownership.detach();managedLease=false;depth=0;
        captureId=0;captureReserved=false;
        // No driver close on physical loss. The real authority revokes its
        // driver leases/descriptors as part of Backend::detach().
    }
    bool beginCapture(){
        if(!signal.onWorker()||depth||!ownership.beginCapture())return false;
        if(ownership.state()==vl::Boot::ManagedReady){
            if(!backend.qualifiedForLegacy()||!backend.beginExternal(vl::Scene::Local,true)){
                quarantine();return false;
            }
            managedLease=true;
            if(!backend.externalLive()){
                backend.endExternal();managedLease=false;quarantine();return false;
            }
        }
        depth=1;captureReserved=false;captureId=0;return true;
    }
    unsigned captureNumber(unsigned highest){
        if(!signal.onWorker()||!ownership.captureHeld()||!live()||captureReserved||highest>=999999)return 0;
        captureReserved=true;
        captureId=managedLease?backend.reserveCapture(highest):highest+1;
        return captureId;
    }
    bool allowManagedRoot(){
        return ownership.state()==vl::Boot::ManagedReady&&ownership.captureHeld()&&
            captureId&&live()&&backend.allowManagedRoot();
    }
    medium::Id managedCaptureSource(){return allowManagedRoot()?backend.managedCaptureSource():medium::Id{};}
    bool finishCapture(bool consistent){
        if(!signal.onWorker()||!ownership.captureHeld()||depth!=1)return false;
        bool ok=consistent&&captureId&&live();
        if(managedLease){
            // External capture consumed an authenticated epoch+number; it
            // must close its exclusive capability and reattach a fresh mount.
            const auto prior=captureId;
            backend.endExternal();managedLease=false;depth=0;
            ok=backend.finishCapture(prior,ok)&&ok&&backend.attached()&&backend.qualifiedForLegacy();
            if(!ok)quarantine();
        }else depth=0;
        captureId=0;captureReserved=false;
        ownership.finishCapture(ok);return ok;
    }
};
} // namespace mylo::delete_board
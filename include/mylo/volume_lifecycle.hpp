#pragma once

// Software ownership schedule. This is intentionally NOT physical card
// pinning or a durability witness. All members live on the UI task; the
// existing MSC read-only worker is fenced separately by an atomic mode.
namespace mylo::volume_lifecycle {
enum class Root { CleanLegacy, Private, Error };
enum class Boot { Cold, Missing, LegacyProbe, ManagedProbe, LegacyReady, ManagedReady, Blocked, Detached };
enum class Scene { Local, Pc, Wifi, Msc };
class Gate {
    Boot boot=Boot::Cold;
    Scene scene=Scene::Local;
    bool writing=false;
    bool ready()const{return boot==Boot::LegacyReady||boot==Boot::ManagedReady;}
public:
    Gate()=default;
    Gate(const Gate&)=delete;
    Gate& operator=(const Gate&)=delete;
    Boot state()const{return boot;}
    Scene current()const{return scene;}
    Boot observe(bool mounted,Root root){
        if(boot!=Boot::Cold){boot=Boot::Blocked;return boot;}
        return boot=!mounted?Boot::Missing:root==Root::CleanLegacy?Boot::LegacyProbe:
            root==Root::Private?Boot::ManagedProbe:Boot::Blocked;
    }
    bool restoreLegacy()const{return boot==Boot::LegacyProbe&&scene==Scene::Local&&!writing;}
    bool finishLegacy(bool restored){
        if(!restoreLegacy())return false;
        boot=restored?Boot::LegacyReady:Boot::Blocked;return restored;
    }
    // Caller must supply the actual board-bound, externally qualified
    // Runtime::attach result, not a feature flag or user input. This gate
    // cannot generate a physical proof and has no access to the driver.
    bool admitManaged(bool proven){
        if(boot!=Boot::ManagedProbe)return false;
        boot=proven?Boot::ManagedReady:Boot::Blocked;return proven;
    }
    bool localRead()const{return ready()&&scene==Scene::Local;}
    bool pcRead()const{return ready()&&!writing&&scene==Scene::Pc;}
    bool wifiRead()const{return ready()&&!writing&&scene==Scene::Wifi;}
    bool rawAllowed()const{return boot==Boot::LegacyReady&&!writing&&scene==Scene::Msc;}
    bool captureAllowed()const{return localRead()&&!writing;}
    bool beginCapture(){
        if(!captureAllowed())return false;
        writing=true;return true;
    }
    void finishCapture(bool consistent){
        if(!writing)return;
        writing=false;if(!consistent)boot=Boot::Blocked;
    }
    bool enter(Scene next,bool allHandlesClosed){
        if(next==Scene::Local||scene!=Scene::Local||writing||!allHandlesClosed||
           boot==Boot::Cold||boot==Boot::LegacyProbe||boot==Boot::ManagedProbe||boot==Boot::Detached||
           (next==Scene::Msc&&boot!=Boot::LegacyReady))return false;
        scene=next;return true;
    }
    bool exit(bool allHandlesClosed){
        if(!allHandlesClosed||writing||scene==Scene::Local||scene==Scene::Msc)return false;
        scene=Scene::Local;return true;
    }
    bool captureHeld()const{return writing;}
    bool canDetach(bool allHandlesClosed)const{
        return allHandlesClosed&&!writing&&scene==Scene::Local;
    }
    void detach(){boot=Boot::Detached;scene=Scene::Local;writing=false;}
};
} // namespace mylo::volume_lifecycle
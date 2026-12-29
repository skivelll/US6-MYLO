#pragma once
#include "medium_recovery.hpp"
#include "registered_probe.hpp"

namespace mylo::mutations {
// One instance per pinned mount, called only by the serialized storage worker.
// Session numbers come from the authenticated dispatcher, never the wire.
template<class Storage> class PhotoService {
    Storage& disk;
    Core<Storage> core;
    enum class Mode { Cold, Ready, Active, Finished, Blocked } mode=Mode::Cold;
    uint64_t owner=0;
    Plan issued;
    string source,mount;
    bool committed=false;
    Code block(Code c){mode=Mode::Blocked;return c;}
    Code available(){
        if(mode==Mode::Cold||mode==Mode::Blocked)return Code::Recovery;
        if(source!=disk.source||mount!=disk.mount)return block(Code::WrongCard);
        return Code::Ok;
    }
    Code authorize(uint64_t session,const Plan& p){
        auto c=available();if(c!=Code::Ok)return c;
        if(!session||session!=owner||issued.token!=p.token)return Code::Forbidden;
        if(issued.id!=p.id||issued.digest!=p.digest||issued.jpegs!=p.jpegs||
           issued.sidecars!=p.sidecars)return Code::Mismatch;
        return Code::Ok;
    }
    Code retire(Code result,bool published){
        if(!disk.lock())return block(Code::Recovery);
        const bool ok=disk.source==source&&disk.mount==mount&&disk.worker().retire()
            &&disk.source==source&&disk.mount==mount;
        disk.unlock();
        if(!ok)return block(Code::Recovery);
        mode=Mode::Finished;committed=published;return result;
    }
    Code check(Code c){
        if(c==Code::Recovery||c==Code::WrongCard)return block(c);
        if(c==Code::Expired)return retire(c,false);
        return c;
    }
public:
    explicit PhotoService(Storage& d):disk(d),core(d){}
    Code start(){
        if(mode!=Mode::Cold)return Code::Busy;
        source=disk.source;mount=disk.mount;
        using State=medium::recovery::State;
        if(!hwtest::registeredCheckpoint("runtime_reconcile_begin")||!disk.lock())return Code::Busy;
        State observed=State::Ambiguous;
        const auto resolved=disk.worker().reconcile(observed);
        disk.unlock();
        if(!hwtest::registeredCheckpoint("runtime_reconcile_end")||resolved!=State::Sealed)return block(Code::Recovery);
        if(source!=disk.source||mount!=disk.mount)return block(Code::WrongCard);
        if(core.recoverVerified()!=Code::Ok||!hwtest::registeredCheckpoint("runtime_recover_end"))return block(Code::Recovery);
        if(retire(Code::Ok,false)!=Code::Ok||!hwtest::registeredCheckpoint("runtime_retire_end"))return block(Code::Recovery);
        mode=Mode::Ready;return available();
    }
    // Revalidate the independently sealed witness before announcing write support.
    // This is an observation only; does not start recovery or provision a disk.
    Code identify(string& result){
        auto c=available();if(c!=Code::Ok)return c;
        if(!disk.lock())return Code::Busy;
        const bool ok=disk.source==source&&disk.mount==mount&&disk.clean()
            &&disk.source==source&&disk.mount==mount;
        disk.unlock();
        if(!ok)return block(Code::Recovery);
        result=source;
        return Code::Ok;
    }
    Code inspect(unsigned n,Key& key,Inspection* info=nullptr){
        auto c=available();if(c!=Code::Ok)return c;
        return mode==Mode::Active?Code::Busy:check(core.inspect(n,key,info));
    }
    // A token is not needed for a sealed receipt. An uncommitted plan is
    // observable only from its existing, authenticated transport session.
    Code status(uint64_t session,const string& card,const string& id,const string& digest,Status& out){
        if(!session)return Code::Forbidden;
        auto c=available();if(c!=Code::Ok)return c;
        if(card!=source)return Code::WrongCard;
        Plan p;p.id=id;p.digest=digest;
        if(mode==Mode::Active&&issued.id==id){
            if(session!=owner)return Code::Forbidden;
            if(issued.digest!=digest)return Code::Mismatch;
            p=issued;
        }
        return check(core.status(card,p,out));
    }
    Code plan(uint64_t session,const Key& key,Action action,const Fact& jpeg,
              const Fact& recipe,Plan& out){
        if(!session)return Code::Forbidden;
        auto c=available();if(c!=Code::Ok)return c;
        if(mode==Mode::Active)return Code::Busy;
        Plan next;
        c=check(core.prepare(key,action,jpeg,recipe,next));
        if(c==Code::Ok){mode=Mode::Active;owner=session;issued=next;out=next;}
        return c;
    }
    Code upload(uint64_t session,const Plan& p,bool recipe,uint64_t pos,const string& bytes,size_t chunkLimit=PutChunkLegacy){
        auto c=authorize(session,p);if(c!=Code::Ok)return c;
        if(mode!=Mode::Active)return Code::TooLate;
        c=check(core.chunk(p,recipe,pos,bytes,chunkLimit));
        switch(c){
            case Code::BadHash:case Code::BadJpeg:case Code::BadRecipe:case Code::Io:
                return retire(c,false);
            default:return c;
        }
    }
    Code finish(uint64_t session,const Plan& p,bool confirmed){
        auto c=authorize(session,p);if(c!=Code::Ok)return c;
        if(mode==Mode::Finished)return confirmed==committed?Code::Ok:Code::TooLate;
        c=check(confirmed?core.commit(p,true):core.abort(p));
        return c==Code::Ok?retire(c,confirmed):c;
    }
    Code poll(){
        auto c=available();if(c!=Code::Ok)return c;
        return mode==Mode::Active?check(core.poll()):Code::Ok;
    }
};
}

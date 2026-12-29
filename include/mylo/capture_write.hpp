#pragma once
#include "photo_revision.hpp"
#include "photo_reservation.hpp"
#include <atomic>

namespace mylo::shot {
using std::string;
inline bool residue(std::string_view name){
    const auto dot=name.rfind('.');
    if(dot==name.npos)return false;
    name.remove_prefix(dot);
    for(auto ext:{".CAP",".TMP",".TXN",".NEW",".OLD"}){
        if(name.size()!=4)continue;
        unsigned i=1;
        while(i<4&&(name[i]==ext[i]||name[i]==ext[i]+32))++i;
        if(i==4)return true;
    }
    return false;
}

// Managed capture may traverse exactly its canonical root journal directory.
inline bool folded_root_name(std::string_view n,std::string_view canonical){
    if(n.size()!=canonical.size())return false;
    for(size_t i=0;i<n.size();++i)if(n[i]!=canonical[i]&&
        !(canonical[i]>='A'&&canonical[i]<='Z'&&n[i]==canonical[i]+32))return false;
    return true;
}
inline bool private_name(std::string_view n){return folded_root_name(n,".MYLO");}
inline bool identity_name(std::string_view n){return folded_root_name(n,"MYLO.ID");}
inline bool parent_entry_allowed(std::string_view name,std::string_view alias,bool directory,bool managedPrivate){
    if(residue(name)||residue(alias))return false;
    if(!private_name(name)&&!private_name(alias))return true;
    return managedPrivate&&directory&&name==".MYLO";
}

// Single serialized writer, fresh numbers only. CAP is an interlock, never
// authority to erase or replay anything on a later mount.
template<class FS> class CaptureWrite {
    FS& fs;
    revision::Transaction<FS> path;
    string original,pending,marker,intent,identity,raw,date,edit,meta;
    bool opened=false,failed=false;
    bool absent(const string& p){return !fs.has(p)&&!fs.fault;}
    static const uint8_t* bytes(const string& s){return reinterpret_cast<const uint8_t*>(s.data());}
    bool owned(){
        return opened&&!failed&&!fs.fault&&fs.text(marker)==intent&&
            fs.text(revision::identity)==identity;
    }
    bool publish(const string& dest,const uint8_t* data,size_t n,const string& sha){
        const auto tmp=dest+".TMP";
        return owned()&&revision::valid_hex(sha,64)&&absent(dest)&&absent(tmp)&&
            fs.put(tmp,data,n)&&fs.hash(tmp)==sha&&owned()&&fs.move(tmp,dest)&&
            absent(tmp)&&fs.hash(dest)==sha;
    }
public:
    CaptureWrite(FS& disk,unsigned id):fs(disk),path(fs,id),original(path.base+".JPG"),pending(original+".TMP"),marker(path.base+".CAP"){}
    CaptureWrite(const CaptureWrite&)=delete;
    bool begin(const uint8_t* data,size_t n){
        if(opened||failed||!data||!n||!path.id||path.id>999999)return false;
        failed=true;
        if(!absent(marker)||!absent(original)||!absent(original+".date")||
           !absent(path.jpg)||!absent(path.meta)||!absent(path.txn)||
           !absent(string(revision::identity)+".NEW")||fs.conflict(path.id))return false;
        raw=fs.digest(data,n);
        if(!revision::valid_hex(raw,64))return false;
        if(absent(revision::identity)){
            const auto key=fs.key();
            const string stage=string(revision::identity)+".NEW";
            if(!revision::valid_hex(key,32)||!fs.put(stage,bytes(key),key.size())||
               fs.text(stage)!=key||!fs.move(stage,revision::identity)||!absent(stage)||
               fs.text(revision::identity)!=key)return false;
        }
        identity=fs.text(revision::identity);
        if(fs.fault||!revision::valid_hex(identity,32))return false;
        intent="CAP1 "+identity+" "+std::to_string(path.id)+" "+raw;
        if(!fs.put(marker,bytes(intent),intent.size())||fs.text(marker)!=intent||
           !fs.listed(path.id,true))return false;
        opened=true;failed=false;
        // The staged original interlocks startup even if unlink(CAP) loses its ACK.
        failed=!owned()||!absent(pending)||!fs.put(pending,data,n)||fs.hash(pending)!=raw||!owned();
        return !failed;
    }
    bool stamp(const string& value){
        if(!owned()||!date.empty()||value.size()!=10)return false;
        date=value;
        failed=!publish(original+".date",bytes(date),date.size(),fs.digest(bytes(date),date.size()));
        return !failed;
    }
    bool copy(const uint8_t* data,size_t n,const string& recipe){
        if(!owned()||!edit.empty()||fs.hash(pending)!=raw)return false;
        failed=true;
        if(!data||n<4||data[0]!=255||data[1]!=216||data[n-2]!=255||data[n-1]!=217)return false;
        edit=fs.digest(data,n);
        meta="{\"version\":1,\"source_id\":\""+identity+"\",\"number\":"+std::to_string(path.id)+
             ",\"original_sha256\":\""+raw+"\",\"edit_sha256\":\""+edit+"\",\"recipe\":"+recipe+"}";
        if(meta.size()>1024)return false;
        failed=false;
        failed=!publish(path.jpg,data,n,edit)||!publish(path.meta,bytes(meta),meta.size(),fs.digest(bytes(meta),meta.size()));
        return !failed;
    }
    bool finish(){
        if(!owned()||fs.hash(pending)!=raw||!fs.listed(path.id,true,true))return false;
        if(date.empty()?!absent(original+".date"):fs.text(original+".date")!=date)return false;
        if(edit.empty()?(!absent(path.jpg)||!absent(path.meta)):
           (fs.hash(path.jpg)!=edit||fs.text(path.meta)!=meta))return false;
        if(!owned())return false;
        opened=false;
        // The last rename is the commit. Before it, any ambiguous result leaves
        // the verified TMP on disk. No cleanup writes follow publication.
        return absent(original)&&fs.drop(marker)&&absent(marker)&&
            fs.listed(path.id,false,true)&&fs.text(revision::identity)==identity&&
            fs.hash(pending)==raw&&absent(original)&&fs.move(pending,original);
    }
};

// Exactly one callback owns the shared sector buffer. A revoked gate never
// reopens without a new boot. A submitted request outlives a timed-out caller.
struct ReaderGate {
    std::atomic<bool> revoked{false},active{false},pending{false};
    struct Lease {
        ReaderGate& gate;
        bool ok=false;
        explicit Lease(ReaderGate& g):gate(g){
            if(g.revoked||g.active.exchange(true))return;
            if(g.revoked||g.pending){g.active=false;return;}
            ok=true;
        }
        Lease(const Lease&)=delete;
        ~Lease(){if(ok)gate.active=false;}
    };
    // Current read activity is distinct from the revoked-and-drained state
    // used before card.end() and deep sleep. An open gate is not busy.
    bool busy()const{return active||pending;}
    bool idle()const{return revoked&&!active&&!pending;}
};
}

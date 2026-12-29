#pragma once
#include "mylo/medium_binding.hpp"
#include "mylo/photo_mutations.hpp"

// Host-only protocol model. No ESP32 implementation of the trusted checkpoint,
// exclusive media lease or provisioning authority is assumed.
namespace mylo::medium {
struct Checkpoint {
    Digest medium{};
    Id source{};
    std::array<Digest,2> slots{};
    std::uint64_t ledgerSeq=0;
    bool pending=false;
};
namespace journal_detail {
using Record=mutations::detail::Record;
using P=mutations::Phase;
using A=mutations::Action;
using std::string;
template<size_t N> bool unpack(const string& s,std::array<Byte,N>& out){
    if(!revision::valid_hex(s,2*N))return false;
    auto value=[](char c){return c<='9'?c-'0':c-'a'+10;};
    for(size_t i=0;i<N;++i)out[i]=Byte(value(s[i*2])*16+value(s[i*2+1]));
    return true;
}
inline bool identity(const Record& r,const Digest& medium,uint64_t first,Binding& k){
    k.medium=medium;k.number=r.number;k.firstSeq=first;
    return unpack(r.source,k.source)&&unpack(r.mount,k.originMount)&&
        unpack(r.id,k.operation)&&unpack(r.digest,k.intent)&&k.valid();
}
inline bool start(const Record& r){
    return r.action==A::Put ? r.phase==P::Receiving&&!r.after[mutations::Meta]
                            : r.phase==P::Applying;
}
inline bool follows(const Record& a,const Record& b){
    if(a.seq==UINT64_MAX||b.seq!=a.seq+1||a.source!=b.source)return false;
    if(mutations::detail::terminal(a.phase))
        return start(b)&&a.id!=b.id&&a.generation==b.generation;
    if(a.id!=b.id||a.number!=b.number||a.mount!=b.mount||a.action!=b.action||
       a.digest!=b.digest||a.before!=b.before)return false;
    const bool commit=b.phase==P::Committed;
    if((commit&&a.generation==UINT64_MAX)||a.generation+unsigned(commit)!=b.generation)return false;
    auto after=a.after;
    switch(a.phase){
    case P::Receiving:
        if(b.phase==P::Ready)after[mutations::Meta]=b.after[mutations::Meta];
        else if(b.phase!=P::Aborted)return false;
        break;
    case P::Ready: if(b.phase!=P::Applying&&b.phase!=P::Aborted)return false;break;
    case P::Applying: if(!commit&&b.phase!=P::Aborted)return false;break;
    case P::Committed: if(b.phase!=P::Done)return false;break;
    default:return false;
    }
    return after==b.after;
}
}
// Port owns a single non-reentrant lease for a whole call. loadAnchor must
// distinguish authorized virgin (zero checkpoint) from missing/corrupt state.
// replaceAnchor requires durable atomic readback and rollback protection.
// No mutation is allowed on ambiguous failure, including a pending checkpoint.
template<class Port> class Journal {
    using Record=journal_detail::Record;
    using P=mutations::Phase;
    using C=Result;
    using string=std::string;
    Port& io;
    const Id mount;
    bool lease(const Checkpoint& a){return mount!=Id{}&&io.lease(a.medium,mount);}
    bool fingerprint(const string& s,Digest& d){
        if(s.empty()){d={};return true;}
        return s.size()==640&&journal_detail::unpack(io.hash(s),d)&&d!=Digest{};
    }
    C load(Checkpoint& a,Record& head,Binding& key){
        if(!io.loadAnchor(a)||a.pending||a.medium==Digest{}||a.source==Id{})return C::Recovery;
        if(!lease(a))return C::WrongCard;
        detail::State state;
        auto rc=detail::load(io,state);
        if(rc!=C::Ok)return rc;
        if(state.seq!=a.ledgerSeq)return C::Recovery;
        Record pair[2];
        for(unsigned i=0;i<2;++i){
            string raw;Digest sha{};
            if(!lease(a))return C::WrongCard;
            if(!io.readSlot(i,raw))return C::Io;
            if(!fingerprint(raw,sha)||sha!=a.slots[i])return C::Recovery;
            if(raw.empty())continue;
            auto& r=pair[i];
            if(!r.decode(raw)||r.encode()!=raw||(r.seq&1)!=i)return C::Recovery;
        }
        if(!lease(a))return C::WrongCard;
        unsigned latest=pair[1].seq>pair[0].seq;
        head=std::move(pair[latest]);
        if(!state.seq)return head.seq?C::Recovery:C::Ok;
        const auto& prev=pair[1-latest];
        if(!head.seq||(head.seq==1?prev.seq!=0:!journal_detail::follows(prev,head)))return C::Recovery;
        const auto first=detail::get(state.blob,129,8);
        if(first>head.seq||!journal_detail::identity(head,a.medium,first,key)||key.source!=a.source||
           detail::encode(key,state.seq,state.bound)!=state.blob)return C::Recovery;
        if(!state.bound&&!mutations::detail::terminal(head.phase))return C::Recovery;
        const auto offset=head.seq-first;
        const bool put=head.action==mutations::Action::Put;
        const uint64_t apply=put?2:0;
        const uint64_t abortedAt=prev.phase==P::Receiving?1:prev.phase==P::Ready?2:apply+1;
        const bool valid=(head.phase==P::Receiving&&put&&!offset)||
            (head.phase==P::Ready&&put&&offset==1)||
            (head.phase==P::Applying&&offset==apply)||
            (head.phase==P::Committed&&offset==apply+1)||
            (head.phase==P::Done&&offset==apply+2)||
            (head.phase==P::Aborted&&offset==abortedAt);
        return valid?C::Ok:C::Recovery;
    }
    C mark(Checkpoint& a,bool pending){
        if(!lease(a))return C::WrongCard;
        a.pending=pending;
        const bool written=io.replaceAnchor(a);
        // A durable write may have raced detach. Never acknowledge it on
        // another medium or attempt a compensating write under a lost lease.
        if(!lease(a))return C::WrongCard;
        return written?C::Ok:C::Io;
    }
public:
    Journal(Port& port,Id current):io(port),mount(current){}
    // Explicit one-time device provisioning, never called from recovery.
    C provision(Digest medium,Id source,bool authorized){
        Checkpoint old{},a{};a.medium=medium;a.source=source;
        if(!authorized||medium==Digest{}||source==Id{}||!io.loadAnchor(old)||
           old.pending||old.medium!=Digest{}||old.source!=Id{}||old.ledgerSeq||
           old.slots!=a.slots||!lease(a))return C::Recovery;
        for(unsigned i=0;i<2;++i){
            Blob b{};string s;
            if(io.read(i,b)!=Read::Missing||!lease(a)||!io.readSlot(i,s)||!s.empty())return C::Recovery;
        }
        return mark(a,false);
    }
    C inspect(Binding& out){
        Checkpoint a;Record head;Binding k;
        out={};auto rc=load(a,head,k);
        if(rc==C::Ok&&(a.ledgerSeq&1))out=k;
        return rc;
    }
    C append(const string& bytes){
        Checkpoint a;Record prev,r;Binding k;
        auto rc=load(a,prev,k);if(rc!=C::Ok)return rc;
        if(!prev.seq)prev.source=revision::hex(a.source.data(),a.source.size());
        if(!r.decode(bytes)||r.encode()!=bytes||!journal_detail::follows(prev,r))
            return C::Recovery;
        const bool begin=mutations::detail::terminal(prev.phase);
        if(begin){
            if((a.ledgerSeq&1)||a.ledgerSeq>UINT64_MAX-2||r.seq>UINT64_MAX-4||
               r.generation==UINT64_MAX||!journal_detail::identity(r,a.medium,r.seq,k)||
               k.source!=a.source||k.originMount!=mount)return C::Recovery;
        }else{
            if(!(a.ledgerSeq&1))return C::Recovery;
            if(k.originMount!=mount&&r.phase!=P::Aborted&&r.phase!=P::Done)return C::WrongCard;
        }
        const unsigned index=r.seq&1;
        Digest digest{};
        if(!fingerprint(bytes,digest))return C::Io;
        rc=mark(a,true);if(rc!=C::Ok)return rc;
        if(begin){
            rc=Ledger<Port>(io).bind(k);if(rc!=C::Ok)return rc;
            ++a.ledgerSeq;
        }
        if(!lease(a))return C::WrongCard;
        if(!io.publish(index,bytes))return C::Io;
        string check;
        if(!lease(a)||!io.readSlot(index,check)||check!=bytes||!lease(a))return C::Recovery;
        Digest other{};
        if(!io.readSlot(1-index,check)||!fingerprint(check,other)||
           other!=a.slots[1-index]||!lease(a))return C::Recovery;
        a.slots[index]=digest;
        return mark(a,false);
    }
    // Caller verifies actual terminal files and absence of scratch under lease.
    C retire(bool filesVerified){
        Checkpoint a;Record head;Binding k;
        auto rc=load(a,head,k);if(rc!=C::Ok)return rc;
        if(!filesVerified||!head.seq||!mutations::detail::terminal(head.phase))return C::Recovery;
        if(!(a.ledgerSeq&1))return C::Ok;
        rc=mark(a,true);if(rc!=C::Ok)return rc;
        rc=Ledger<Port>(io).release(k);if(rc!=C::Ok)return rc;
        ++a.ledgerSeq;
        return mark(a,false);
    }

};
}

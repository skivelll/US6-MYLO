#pragma once
#include "mylo/medium_journal.hpp"

// Isolated CP01 worker model. The independent witness is a port assumption,
// not an NVS implementation. No device entry point or protocol capability.
namespace mylo::medium::recovery {
using namespace journal_detail;
using Bytes=std::array<Byte,332>;
enum class Step:Byte { Sealed, Bind, Publish, Release };
enum class State { Sealed, Pending, BoundPending, ReleasePending, OrphanedBound, Ambiguous };
struct Witness {
    uint64_t serial=0;
    Digest head{},prior{};
    bool operator==(const Witness& b)const{return serial==b.serial&&head==b.head&&prior==b.prior;}
};
struct Frame {
    uint64_t serial=0,ledger=0,seq=0,generation=0;
    Binding key{};
    A action=A::DeleteEdit;
    P phase=P::Idle,next=P::Idle;
    Step step=Step::Sealed;
    Byte target=0;
    std::array<Digest,4> slots{};
    Digest expected{};
    bool orphan()const{return (ledger&1)&&seq<key.firstSeq;}
};
inline uint32_t crc(const Bytes& b){
    uint32_t c=0xffffffffu;
    for(size_t i=0;i<328;++i){
        c^=b[i];
        for(int j=0;j<8;++j)c=(c>>1)^((c&1)?0xedb88320u:0);
    }
    return ~c;
}
inline Bytes encode(const Frame& a){
    Bytes b{'C','P','0','1',Byte(a.step!=Step::Sealed),Byte(a.step),a.target,0};
    size_t pos=8;
    auto put=[&](uint64_t v,unsigned n=8){while(n--){b[pos++]=Byte(v);v>>=8;}};
    auto copy=[&](const auto& arr){for(auto v:arr)b[pos++]=v;};
    put(a.serial);put(a.ledger);put(a.seq);put(a.key.firstSeq);put(a.generation);
    copy(a.key.medium);copy(a.key.source);copy(a.key.originMount);copy(a.key.operation);copy(a.key.intent);
    put(a.key.number,4);put(Byte(a.action),1);put(Byte(a.phase),1);put(Byte(a.next),1);
    Byte mask=0;
    for(unsigned i=0;i<4;++i)if(a.slots[i]!=Digest{})mask|=Byte(1u<<i);
    put(mask,1);for(auto& h:a.slots)copy(h);copy(a.expected);put(crc(b),4);
    return b;
}
inline bool decode(const Bytes& b,Frame& out){
    Frame a;
    size_t pos=8;
    auto get=[&](unsigned n=8){uint64_t v=0;for(unsigned i=0;i<n;++i)v|=uint64_t(b[pos++])<<(8*i);return v;};
    auto copy=[&](auto& arr){for(auto& v:arr)v=b[pos++];};
    a.step=Step(b[5]);a.target=b[6];
    a.serial=get();a.ledger=get();a.seq=get();a.key.firstSeq=get();a.generation=get();
    copy(a.key.medium);copy(a.key.source);copy(a.key.originMount);copy(a.key.operation);copy(a.key.intent);
    a.key.number=uint32_t(get(4));a.action=A(get(1));a.phase=P(get(1));a.next=P(get(1));++pos;
    for(auto& h:a.slots)copy(h);
    copy(a.expected);
    if(!a.serial||a.key.medium==Digest{}||a.key.source==Id{}||a.step>Step::Release||
       a.target>3||a.action>A::Put||a.phase>P::Aborted||a.next>P::Aborted||
       (a.step==Step::Sealed)!=(a.expected==Digest{})||
       (a.step==Step::Sealed&&(a.target||a.next!=P::Idle))||
       ((a.ledger||a.step==Step::Bind)&&!a.key.valid())||encode(a)!=b)return false;
    out=a;return true;
}
inline bool pendingFrom(const Frame& a,const Frame& p){
    if(a.step!=Step::Sealed||a.serial==UINT64_MAX||p.serial!=a.serial+1||
       p.step==Step::Sealed||p.target>3||p.expected==Digest{}||
       p.expected==a.slots[p.target])return false;
    Frame x=a;x.serial++;x.step=p.step;x.target=p.target;x.expected=p.expected;x.next=p.next;
    if(p.step==Step::Bind){
        if(!mutations::detail::terminal(a.phase)||(a.ledger&1)||a.ledger>UINT64_MAX-2||
           a.seq>UINT64_MAX-5||a.generation==UINT64_MAX||!p.key.valid()||
           p.key.medium!=a.key.medium||p.key.source!=a.key.source||p.key.firstSeq!=a.seq+1||
           p.key.operation==a.key.operation||p.target!=1||p.next!=P::Idle)return false;
        x.key=p.key;x.action=p.action;
    }else if(p.step==Step::Release){
        if(!(a.ledger&1)||a.ledger==UINT64_MAX||a.orphan()||p.target||p.next!=P::Idle||
           !mutations::detail::terminal(a.phase))return false;
    }else{
        if(!(a.ledger&1)||a.seq==UINT64_MAX||p.target!=2+((a.seq+1)&1))return false;
        if(a.orphan()){
            if(p.next!=(a.action==A::Put?P::Receiving:P::Applying))return false;
        }else switch(a.phase){
        case P::Receiving:if(p.next!=P::Ready&&p.next!=P::Aborted)return false;
            break;
        case P::Ready:if(p.next!=P::Applying&&p.next!=P::Aborted)return false;
            break;
        case P::Applying:if((p.next!=P::Committed&&p.next!=P::Aborted)||
                           (p.next==P::Committed&&a.generation==UINT64_MAX))return false;
            break;
        case P::Committed:if(p.next!=P::Done)return false;
            break;
        default:return false;
        }
    }
    return encode(x)==encode(p);
}
inline Frame advanced(Frame p){
    ++p.serial;p.slots[p.target]=p.expected;
    if(p.step==Step::Publish){
        ++p.seq;p.phase=p.next;
        if(p.phase==P::Committed)++p.generation;
    }else ++p.ledger;
    p.target=0;p.expected={};p.next=P::Idle;p.step=Step::Sealed;
    return p;
}

// Port owns an exclusive mount lease for the entire operation. readWitness
// returns an authenticated virgin tuple only on deliberate first provisioning.
// cas atomically advances the independent tuple. An uncertain result is never
// retried in the same session. All low-level writes include durable readback.
template<class Port,unsigned N=3> class Worker {
    static_assert(N==2||N==3,"CP01 requires two or three keys");
    Port& io;
    Id mount;
    Witness ref{};
    Frame head{},prior{};
    bool lease()const{return mount!=Id{}&&io.lease(head.key.medium,mount);}
    template<class B> bool digest(const B& raw,Digest& d){
        return io.sha(reinterpret_cast<const Byte*>(raw.data()),raw.size(),d)&&d!=Digest{};
    }
    bool loadOne(uint64_t n,const Digest& hash,Frame& f){
        Bytes b{};Digest actual{};
        return io.readCP(n%N,b)&&digest(b,actual)&&actual==hash&&decode(b,f)&&f.serial==n;
    }
    bool load(){
        if(!io.readWitness(ref)||ref.serial<2||!loadOne(ref.serial,ref.head,head)||
           !lease()||!loadOne(ref.serial-1,ref.prior,prior)||!lease())return false;
        if(head.step!=Step::Sealed)return pendingFrom(prior,head)&&head.serial!=UINT64_MAX;
        if(head.serial==2){
            Frame base{};base.key.medium=head.key.medium;base.key.source=head.key.source;base.serial=1;
            if(encode(base)!=encode(prior))return false;
            base.serial=2;return encode(base)==encode(head);
        }
        if(prior.step==Step::Sealed||prior.key.medium!=head.key.medium||
           prior.key.source!=head.key.source)return false;
        if(encode(advanced(prior))==encode(head))return true;
        // A confirmed no-op restores the preceding context. A failed BIND
        // may have proposed a different operation, never copy its identity.
        Frame old=prior;old.serial++;old.step=Step::Sealed;old.expected={};old.target=0;old.next=P::Idle;
        if(prior.step==Step::Bind){old.key=head.key;old.action=head.action;}
        return encode(old)==encode(head);
    }
    bool publish(const Frame& candidate){
        if(!lease()||ref.serial==UINT64_MAX||candidate.serial!=ref.serial+1)return false;
        const Bytes b=encode(candidate);Witness next{candidate.serial,{},ref.head};
        if(!digest(b,next.head))return false;
        const bool wrote=io.writeCP(next.serial%N,b);
        if(!lease()||!wrote)return false;
        Frame check;
        if(!loadOne(next.serial,next.head,check)||!lease())return false;
        const bool confirmed=io.cas(ref,next);
        if(!lease()||!confirmed)return false;
        Witness actual;
        if(!io.readWitness(actual)||!(actual==next)||!lease())return false;
        if(!loadOne(next.serial,next.head,check)||
           (next.serial>1&&!loadOne(next.serial-1,next.prior,check)))return false;
        if(!lease())return false;
        ref=next;prior=head;head=candidate;return true;
    }
    bool fingerprints(std::array<Digest,4>& out){
        for(unsigned i=0;i<2;i++){
            Blob b{};
            if(!lease())return false;
            auto rc=io.read(i,b);
            if(rc==Read::Error||(rc==Read::Ok&&!digest(b,out[i])))return false;
            string s;
            if(!lease()||!io.readSlot(i,s))return false;
            if(!s.empty()&&(s.size()!=640||!digest(s,out[i+2])))return false;
        }
        return lease();
    }
    struct View {
        Port& io;
        const Frame& f;
        bool loadAnchor(Checkpoint& c){
            c={f.key.medium,f.key.source,{f.slots[2],f.slots[3]},f.ledger,false};return true;
        }
        bool lease(const Digest& d,const Id& id){return io.lease(d,id);}
        Read read(unsigned i,Blob& b){return io.read(i,b);}
        bool readSlot(unsigned i,string& s){return io.readSlot(i,s);}
        string hash(const string& s){return io.hash(s);}
    };
    bool verify(const Frame& f,Record& r){
        if(f.orphan())return false;
        View v{io,f};Binding k;
        if(Journal<View>(v,mount).inspect(k)!=Result::Ok)return false;
        if(!f.seq)return !f.ledger&&f.phase==P::Idle&&!f.generation;
        string bytes;
        if(!lease()||!io.readSlot(f.seq&1,bytes)||!r.decode(bytes)||!lease())return false;
        if(r.seq!=f.seq||r.generation!=f.generation||r.phase!=f.phase||r.action!=f.action||
           !journal_detail::identity(r,f.key.medium,f.key.firstSeq,k))return false;
        return detail::encode(k,f.ledger,true)==detail::encode(f.key,f.ledger,true);
    }
    bool clean(Record& r){
        std::array<Digest,4> actual{};
        return load()&&head.step==Step::Sealed&&fingerprints(actual)&&head.slots==actual&&verify(head,r);
    }
    bool prepare(Step kind,const Binding& key,A action,P next,const Digest& hash){
        if(head.serial>UINT64_MAX-2)return false;
        Frame p=head;p.serial++;p.step=kind;p.key=key;p.action=action;p.next=next;p.expected=hash;
        p.target=kind==Step::Publish?Byte(2+((head.seq+1)&1)):Byte((head.ledger+1)&1);
        return pendingFrom(head,p)&&publish(p);
    }
    bool confirm(){
        const Frame f=advanced(head);std::array<Digest,4> actual{};
        return fingerprints(actual)&&actual==f.slots&&publish(f);
    }
    bool ledger(const Binding& k,A a,bool bind){
        const auto blob=detail::encode(k,head.ledger+1,bind);Digest d{};
        if(!digest(blob,d)||!prepare(bind?Step::Bind:Step::Release,k,a,P::Idle,d)||!lease())return false;
        Ledger<Port> store(io);
        auto rc=bind?store.bind(k):store.release(k);
        return lease()&&rc==Result::Ok&&confirm();
    }

public:
    Worker(Port& p,Id id):io(p),mount(id){}
    // Only a trusted factory can authorize this. Never infer virgin state
    // from two empty keys, a reset or an empty SD.
    bool provision(Digest cid,Id source,bool authorized){
        head={};head.key.medium=cid;head.key.source=source;
        if(!authorized||cid==Digest{}||source==Id{}||!lease()||!io.virgin()||
           !io.readWitness(ref)||!(ref==Witness{}))return false;
        std::array<Digest,4> slots{};
        if(!fingerprints(slots)||slots!=head.slots)return false;
        Frame f=head;f.serial=1;
        if(!publish(f))return false;
        ++f.serial;return publish(f);
    }
    bool inspect(Binding& bound){
        bound={};Record r;
        if(!clean(r))return false;
        if(head.ledger&1)bound=head.key;
        return true;
    }
    // Caller supplies the Core's next canonical record, never client bytes.
    bool append(const string& bytes){
        Record old,r;
        if(!clean(old)||!r.decode(bytes)||bytes!=r.encode())return false;
        if(!old.seq)old.source=revision::hex(head.key.source.data(),head.key.source.size());
        if(!journal_detail::follows(old,r))return false;
        const bool first=mutations::detail::terminal(old.phase);
        if(first){
            Binding k;
            if((head.ledger&1)||head.ledger>UINT64_MAX-2||head.serial>UINT64_MAX-14||
               r.seq>UINT64_MAX-4||r.generation==UINT64_MAX||
               !journal_detail::identity(r,head.key.medium,r.seq,k)||k.source!=head.key.source||
               k.originMount!=mount||!io.reserved(r)||!ledger(k,r.action,true))return false;
        }else if(!(head.ledger&1)||(head.key.originMount!=mount&&
                    r.phase!=P::Aborted&&r.phase!=P::Done))return false;
        Digest d{};
        if(!digest(bytes,d)||!prepare(Step::Publish,head.key,r.action,r.phase,d)||!lease())return false;
        const bool wrote=io.publish(unsigned(r.seq&1),bytes);
        return lease()&&wrote&&confirm();
    }
    // Called under exclusive lease at boot BEFORE Core.recoverVerified().
    // An orphan has no MUT2 terminal receipt and cannot be retired here.
    // proof checks the actual role tree, scratch ownership and legacy debris.
    State reconcile(State& observed){
        observed=State::Ambiguous;
        std::array<Digest,4> hashes{};
        if(!load()||!fingerprints(hashes))return State::Ambiguous;
        Frame candidate=head;
        if(head.step!=Step::Sealed){
            const bool old=hashes==head.slots;
            candidate=old?prior:advanced(head);
            candidate.serial=head.serial+1;
            if(candidate.slots!=hashes)return State::Ambiguous;
            observed=head.step==Step::Bind?State::BoundPending:
                head.step==Step::Release?State::ReleasePending:State::Pending;
        }else if(hashes!=head.slots)return State::Ambiguous;
        if(candidate.orphan())return State::OrphanedBound;
        Record r;
        if(!verify(candidate,r)||!io.proven(r)||!lease())return State::Ambiguous;
        if(head.step!=Step::Sealed&&!publish(candidate))return State::Ambiguous;
        if(observed==State::Ambiguous)observed=State::Sealed;
        return State::Sealed;
    }
    // Only after the Core has completed. A previously sealed release is
    // checked but never written twice.
    bool retire(){
        Record r;
        if(!clean(r)||!mutations::detail::terminal(r.phase)||!io.proven(r)||!lease())return false;
        if(!(head.ledger&1))return true;
        if(head.ledger==UINT64_MAX)return false;
        return ledger(head.key,head.action,false);
    }
};
} // namespace mylo::medium::recovery

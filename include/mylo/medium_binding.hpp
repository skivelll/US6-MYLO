#pragma once
#include <array>
#include <cstdint>
#include <cstddef>
#include <algorithm>

namespace mylo::medium {
using Byte=std::uint8_t;
using Cid=std::array<Byte,16>;
using Digest=std::array<Byte,32>;
using Id=std::array<Byte,16>;

// SPI transaction, bus lease, CS and trailing clocks belong to the caller.
// io.transfer(byte) and io.expired() use one deadline for the whole exchange.
inline Byte crc7(const Byte* bytes,std::size_t size){
    Byte r=0;
    for(std::size_t i=0;i<size;++i){
        Byte b=bytes[i];
        for(int bit=0;bit<8;++bit){
            r<<=1;
            if((b^r)&128)r^=9;
            b<<=1;
        }
    }
    return Byte((r<<1)|1);
}
inline std::uint16_t crc16(const Cid& cid){
    std::uint16_t r=0;
    for(Byte b:cid){
        r^=std::uint16_t(b)<<8;
        for(int bit=0;bit<8;++bit)r=(r<<1)^((r&0x8000)?0x1021:0);
    }
    return r;
}
template<class IO> bool readCid(IO& io,Cid& out){
    out={};
    const auto poll=[&](unsigned limit,Byte idle,Byte expected){
        while(limit-- && !io.expired()){
            const Byte b=io.transfer(0xff);
            if(b!=idle)return b==expected;
        }
        return false;
    };
    // Refuse a card still busy instead of sending a command into a write.
    if(io.expired()||io.transfer(0xff)!=0xff)return false;
    const Byte command[]={0x4a,0,0,0,0};
    for(auto b:command)io.transfer(b);
    io.transfer(crc7(command,5));
    if(!poll(8,0xff,0)||!poll(4096,0xff,0xfe))return false;
    Cid cid{};
    for(auto& b:cid)b=io.transfer(0xff);
    const auto high=io.transfer(0xff);
    const auto low=io.transfer(0xff);
    if(io.expired()||!cid[0]||cid[0]==0xff||crc7(cid.data(),15)!=cid[15]||
       crc16(cid)!=((unsigned(high)<<8)|low))return false;
    out=cid;
    return true;
}

// All IDs are decoded fixed-size bytes, never NUL-terminated strings.
struct Binding {
    Digest medium{},intent{};
    Id source{},originMount{},operation{};
    std::uint32_t number=0;
    std::uint64_t firstSeq=0;
    bool valid()const{
        return medium!=Digest{} && intent!=Digest{} && source!=Id{} &&
            originMount!=Id{} && operation!=Id{} && number && number<=999999 && firstSeq;
    }
};
using Blob=std::array<Byte,141>;
enum class Read { Missing, Ok, Error };
enum class Result { Ok, Busy, WrongCard, Recovery, Io };
namespace detail {
inline std::uint32_t crc(const Blob& b){
    std::uint32_t c=0xffffffffu;
    for(std::size_t i=0;i<b.size()-4;++i){
        c^=b[i];
        for(int j=0;j<8;++j)c=(c>>1)^((c&1)?0xedb88320u:0);
    }
    return ~c;
}
inline void put(Blob& b,unsigned off,std::uint64_t v,unsigned n){
    for(unsigned i=0;i<n;++i){b[off+i]=Byte(v);v>>=8;}
}
inline std::uint64_t get(const Blob& b,unsigned off,unsigned n){
    std::uint64_t v=0;
    while(n)v=(v<<8)|b[off+--n];
    return v;
}
inline Blob encode(const Binding& key,std::uint64_t seq,bool bound){
    Blob b{'M','B','0','1'};
    put(b,4,seq,8);b[12]=bound;
    auto it=b.begin()+13;
    auto add=[&](const auto& a){it=std::copy(a.begin(),a.end(),it);};
    add(key.medium);add(key.intent);add(key.source);add(key.originMount);add(key.operation);
    put(b,125,key.number,4);put(b,129,key.firstSeq,8);put(b,137,crc(b),4);
    return b;
}
struct State {Blob blob{};std::uint64_t seq=0;bool bound=false;};
template<class Store> Result load(Store& store,State& state){
    state={};
    unsigned count=0;
    for(unsigned i=0;i<2;++i){
        Blob b{};
        const auto rc=store.read(i,b);
        if(rc==Read::Missing)continue;
        if(rc!=Read::Ok)return Result::Io;
        const auto seq=get(b,4,8);
        if(!seq||(seq&1)!=i||b[12]!=(seq&1)||get(b,137,4)!=crc(b)||
           b[0]!='M'||b[1]!='B'||b[2]!='0'||b[3]!='1')return Result::Recovery;
        if(count && !(state.seq-1==seq || seq-1==state.seq))return Result::Recovery;
        if(seq>state.seq)state={b,seq,b[12]!=0};
        ++count;
    }
    if(count==1 && state.seq!=1)return Result::Recovery;
    return Result::Ok;
}
}

// Store is exclusive for the whole call. Never call bind during recovery.
// The caller must have checked the SD journal before bind and verified
// DONE/ABORTED + actual files before release, under the same pinned lease.
template<class Store> class Ledger {
    Store& store;
    Result change(const Binding& key,bool bind){
        if(!key.valid())return Result::Recovery;
        detail::State s;
        auto rc=detail::load(store,s);
        if(rc!=Result::Ok)return rc;
        const bool same=s.seq && s.blob==detail::encode(key,s.seq,s.bound);
        if(s.bound==bind)return same?Result::Ok:(bind?Result::Busy:Result::Recovery);
        if((!bind&&!same)||(bind&&same)||s.seq==UINT64_MAX)return Result::Recovery;
        const auto next=detail::encode(key,s.seq+1,bind);
        if(!store.write((s.seq+1)&1,next))return Result::Io;
        detail::State check;
        rc=detail::load(store,check);
        if(rc!=Result::Ok)return rc;
        return check.blob==next?Result::Ok:Result::Recovery;
    }
public:
    explicit Ledger(Store& s):store(s){}
    Result bind(const Binding& key){return change(key,true);}
    Result release(const Binding& key){return change(key,false);}
    Result verify(const Binding& key,const Digest& fresh,const Id& current,bool pinned)const{
        if(!pinned||!key.valid()||fresh!=key.medium||current==Id{}||current==key.originMount)
            return Result::WrongCard;
        detail::State s;
        auto rc=detail::load(store,s);
        if(rc!=Result::Ok)return rc;
        return s.bound&&s.blob==detail::encode(key,s.seq,true)?Result::Ok:Result::WrongCard;
    }
};
}

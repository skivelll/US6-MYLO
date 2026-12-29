#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace mylo::direct {

// Half-duplex MYL1. One loop task owns the wire. Call expire(now) before
// servicing I/O and abort the enclosing command if it returns true.
class Wire {
    static constexpr std::size_t header_size=16;
    inline static constexpr std::uint8_t magic[4]={'M','Y','L','1'};
    std::uint8_t header_[header_size]{};
    char request_[4353]{}; // bounded extension; default gate still 1024
    std::size_t rx_=0, size_=0, tx_=0, sent_=0;
    std::uint32_t sequence_=0, errors_=0, started_=0, progress_=0;
    const std::uint8_t* data_=nullptr;

    static std::uint32_t get(const std::uint8_t* p) {
        return std::uint32_t(p[0])|(std::uint32_t(p[1])<<8)|
               (std::uint32_t(p[2])<<16)|(std::uint32_t(p[3])<<24);
    }
    static void put(std::uint8_t* p,std::uint32_t v) {
        for(unsigned i=0;i<4;++i)p[i]=std::uint8_t(v>>(8*i));
    }
    void fail() {++errors_;reset();}

public:
    static constexpr std::size_t max_request=1024,max_extended_request=4352,max_response=32768;
    static std::uint32_t crc32(const void* bytes,std::size_t n) {
        // Reflected IEEE CRC-32, as in zlib.crc32. A nibble table keeps
        // the memory footprint small and is shared with the host tests.
        static constexpr std::uint32_t table[]={
            0,0x1db71064u,0x3b6e20c8u,0x26d930acu,
            0x76dc4190u,0x6b6b51f4u,0x4db26158u,0x5005713cu,
            0xedb88320u,0xf00f9344u,0xd6d6a3e8u,0xcb61b38cu,
            0x9b64c2b0u,0x86d3d2d4u,0xa00ae278u,0xbdbdf21cu
        };
        auto p=static_cast<const std::uint8_t*>(bytes);
        std::uint32_t c=0xffffffffu;
        for(std::size_t i=0;i<n;++i){
            c^=p[i];
            c=(c>>4)^table[c&15];
            c=(c>>4)^table[c&15];
        }
        return ~c;
    }
    void reset() {
        rx_=size_=tx_=sent_=0;
        sequence_=0;
        data_=nullptr;
        request_[0]=0;
    }
    // FIFO-accepted body bytes only; this is not an acknowledgement from the host.
    std::size_t payload_accepted() const {return sent_>header_size?sent_-header_size:0;}
    bool receiving() const {return rx_!=0;}
    bool busy() const {return data_!=nullptr;}
    std::uint32_t errors() const {return errors_;}
    const char* request() const {return request_;}
    std::size_t request_size() const {return size_;}
    std::uint32_t sequence() const {return sequence_;}
    bool expire(std::uint32_t now) {
        if(!receiving()&&!busy())return false;
        if(std::uint32_t(now-progress_)<(busy()?3000u:1500u) &&
           std::uint32_t(now-started_)<(busy()?15000u:5000u))return false;
        fail();
        return true;
    }

    // Stop feeding when true and handle this request before the next frame.
    // The reader must not forward unrecognized bytes to a diagnostic parser.
    bool feed(std::uint8_t byte,std::uint32_t now,bool extended=false) {
        if(busy())return false;
        if(receiving()&&size_>max_request&&!extended){fail();return false;}
        if(rx_<sizeof magic && byte!=magic[rx_]){
            rx_=0;
            if(byte!=magic[0])return false;
        }
        if(!rx_){started_=now;size_=0;}
        progress_=now;
        if(rx_<header_size){
            header_[rx_++]=byte;
            if(rx_==header_size){
                size_=get(header_+8);
                if(!size_||size_>(extended?max_extended_request:max_request))fail();
            }
            return false;
        }
        request_[rx_-header_size]=static_cast<char>(byte);
        if(++rx_!=header_size+size_)return false;
        if(crc32(request_,size_)!=get(header_+12)||std::memchr(request_,0,size_)){
            fail();return false;
        }
        request_[size_]=0;
        sequence_=get(header_+4);
        rx_=0;
        return true;
    }

    // Source must remain alive and unchanged until !busy() or reset().
    bool send(std::uint32_t sequence,const void* bytes,std::size_t n,std::uint32_t now) {
        if(busy()||receiving()||!bytes||!n||n>max_response)return false;
        std::memcpy(header_,magic,sizeof magic);
        put(header_+4,sequence);put(header_+8,std::uint32_t(n));
        put(header_+12,crc32(bytes,n));
        data_=static_cast<const std::uint8_t*>(bytes);
        tx_=n+header_size;sent_=0;
        started_=progress_=now;
        return true;
    }

    // Sink methods must be nonblocking. No spins when the host stalls or a
    // FIFO fills. Limit each call to a full-speed CDC packet.
    template<class Sink>
    std::size_t pump(Sink& sink,std::uint32_t now,std::size_t budget=256) {
        std::size_t total=0;
        for(unsigned calls=0;busy()&&total<budget&&calls<17;++calls){
            const auto room=sink.availableForWrite();
            if(room<=0)break;
            const bool header=sent_<header_size;
            const auto* ptr=header?header_+sent_:data_+(sent_-header_size);
            auto n=(header?header_size:tx_)-sent_;
            if(n>64)n=64;
            if(n>std::size_t(room))n=std::size_t(room);
            if(n>budget-total)n=budget-total;
            const auto accepted=std::size_t(sink.write(ptr,n));
            if(!accepted||accepted>n)break;
            sent_+=accepted;total+=accepted;progress_=now;
            if(sent_==tx_)data_=nullptr;
            if(accepted<n)break;
        }
        return total;
    }
};
}

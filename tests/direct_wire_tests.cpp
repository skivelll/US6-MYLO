#include "../firmware/direct_wire.hpp"
#include "test.hpp"
#include <algorithm>
#include <string>
#include <vector>

using mylo::direct::Wire;
using Bytes=std::vector<std::uint8_t>;
namespace {
// desktop.usb_link.pack(0x04030201, b'123456789')
const Bytes golden={'M','Y','L','1',1,2,3,4,9,0,0,0,0x26,0x39,0xf4,0xcb,
                    '1','2','3','4','5','6','7','8','9'};
struct Sink {
    int room=64;
    std::size_t limit=64;
    unsigned calls=0;
    Bytes data;
    int availableForWrite() const {return room;}
    std::size_t write(const std::uint8_t* p,std::size_t n){
        ++calls;
        CHECK(room>0&&n<=std::size_t(room)&&n<=64);
        n=std::min(n,limit);
        data.insert(data.end(),p,p+n);
        return n;
    }
};
bool feed(Wire& w,const Bytes& packet,std::uint32_t now=0){
    for(std::size_t i=0;i<packet.size();++i){
        if(w.feed(packet[i],now)){
            CHECK(i+1==packet.size());
            return true;
        }
    }
    return false;
}
Bytes frame(const std::string& body){
    Wire w;Sink s;
    CHECK(w.send(8,body.data(),body.size(),0));
    while(w.busy())CHECK(w.pump(s,0)>0);
    return s.data;
}
}
int main(){
    test("MYL1_python_fixture_and_fragmented_read",[]{
        Wire w;
        for(auto c:std::string("noiseMMYMM"))CHECK(!w.feed(c,0));
        CHECK(feed(w,golden));
        CHECK(w.sequence()==0x04030201);
        CHECK(!w.receiving()&&w.request_size()==9);
        CHECK(std::string(w.request())=="123456789");
        CHECK(w.send(w.sequence(),w.request(),w.request_size(),5));
        Sink s;
        CHECK(w.pump(s,8)==golden.size());
        CHECK(!w.busy()&&s.data==golden&&w.errors()==0);
    });
    test("MYL1_bounded_request_rejects_corruption_then_reconnects",[]{
        Wire w;
        auto bytes=golden;
        bytes.back()^=1;
        CHECK(!feed(w,bytes));
        CHECK(!feed(w,frame(std::string("x\0y",3))));
        for(auto length:{0u,1025u,0xffffffffu}){
            auto header=golden;header.resize(16);
            for(unsigned i=0;i<4;++i)header[8+i]=std::uint8_t(length>>(8*i));
            CHECK(!feed(w,header));
            CHECK(!w.receiving());
        }
        CHECK(w.errors()==5);
        const std::string large(1024,'*');
        CHECK(feed(w,frame(large)));
        CHECK(w.request_size()==1024&&w.request()==large);
        CHECK(feed(w,golden));
        CHECK(std::string(w.request())=="123456789");
    });
    test("MYL1_full_binary_response_matches_python",[]{
        // pack(0xfecdaa01, bytes(range(256))*128)
        Wire w;Sink s;Bytes data(32768);
        for(std::size_t i=0;i<data.size();++i)data[i]=std::uint8_t(i);
        const Bytes h={'M','Y','L','1',1,0xaa,0xcd,0xfe,0,0x80,0,0,0xb2,0x26,0x77,0x21};
        CHECK(!w.send(1,nullptr,1,0));
        CHECK(!w.send(1,data.data(),0,0));
        CHECK(!w.send(1,data.data(),32769,0));
        CHECK(w.send(0xfecdaa01,data.data(),data.size(),0));
        CHECK(!w.send(2,data.data(),1,0));
        CHECK(!w.feed('M',0)&&!w.receiving());
        CHECK(w.pump(s,5,1024)==1024);
        while(w.busy())CHECK(w.pump(s,6)>0);
        CHECK(s.data.size()==h.size()+data.size());
        CHECK(std::equal(h.begin(),h.end(),s.data.begin()));
        CHECK(std::equal(data.begin(),data.end(),s.data.begin()+h.size()));
    });
    test("MYL1_partial_and_blocked_writes_never_spin",[]{
        Wire w;Sink s;
        CHECK(w.send(0x04030201,"123456789",9,0));
        s.room=-1;CHECK(!w.pump(s,0));
        s.room=0;CHECK(!w.pump(s,0)&&s.calls==0);
        s.room=4;s.limit=0;CHECK(!w.pump(s,1)&&s.calls==1);
        s.limit=2;CHECK(w.pump(s,2)==2&&s.calls==2);
        s.limit=64;CHECK(w.pump(s,3,3)==3);
        s.room=1;CHECK(w.pump(s,4,1024)==17);
        while(w.busy())CHECK(w.pump(s,6)>0);
        CHECK(s.data==golden);
    });
    test("MYL1_fifo_body_counter_excludes_header_and_survives_complete_until_reset",[]{
        Wire w;Sink s;
        CHECK(w.send(7,"123456789",9,0));
        CHECK(w.payload_accepted()==0);
        CHECK(w.pump(s,1,15)==15&&w.payload_accepted()==0);
        CHECK(w.pump(s,2,1)==1&&w.payload_accepted()==0);
        CHECK(w.pump(s,3,4)==4&&w.payload_accepted()==4);
        CHECK(w.pump(s,4,64)==5&&w.payload_accepted()==9&&!w.busy());
        w.reset();CHECK(w.payload_accepted()==0);
    });
    test("MYL1_interrupted_header_and_payload_timeouts_wrap_and_reset",[]{
        Wire w;const std::uint32_t start=0xffffff00u;
        CHECK(!w.feed('M',start));
        CHECK(!w.send(1,"x",1,start));
        CHECK(!w.expire(start+1499));CHECK(w.expire(start+1500));
        Bytes partial=golden;partial.pop_back();
        CHECK(!feed(w,partial));
        CHECK(w.expire(1500));CHECK(!w.expire(1501));
        CHECK(feed(w,golden));
        CHECK(w.send(1,"x",1,start));CHECK(!w.expire(start+2999));
        CHECK(w.expire(start+3000));CHECK(!w.busy());
        CHECK(w.errors()==3);CHECK(feed(w,golden));
        w.reset();CHECK(!w.receiving()&&!w.busy()&&!w.request_size());
    });
    test("MYL1_slow_trickle_has_absolute_deadline",[]{
        Wire w;
        for(unsigned i=0;i<5;++i)CHECK(!w.feed(golden[i],1000*i));
        CHECK(w.expire(5000));
        Sink s; s.room=1;
        CHECK(w.send(3,"x",1,0));
        for(unsigned i=0;i<15;++i)CHECK(w.pump(s,1000*i,1)==1);
        CHECK(w.expire(15000));CHECK(!w.busy());
    });
}

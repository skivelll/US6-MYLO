#include "sleep_power.hpp"
#include "mylo/shutter_button.hpp"
#include "test.hpp"
#include <array>
using namespace mylo;
using sleep_power::Result;
struct Probe {
    std::array<std::uint8_t,21> reg{};
    int nack=0,flip=0;
    explicit Probe(bool usb=false){
        reg[20]=12;reg[3]=10;reg[4]=2;reg[6]=0x42;reg[7]=0x8d;
        if(usb){reg[17]=0x98;reg[11]=0xa6;}
    }
    Result run(){
        int n=0;
        return sleep_power::inspect([&](unsigned a,std::uint8_t& v){
            CHECK(a!=12);if(++n==nack)return false;
            v=reg.at(a);if(n==flip)v^=a==3?16:128;
            return true;
        });
    }
};
int main(){
    test("timer battery and USB valid held profiles",[]{
        CHECK(Probe().run()==Result::Battery);
        for(unsigned type=1;type<=6;++type){Probe p(true);p.reg[11]=(type<<5)|4;CHECK(p.run()==Result::Usb);}
    });
    test("read failure at every position prevents sleeping or confirming USB",[]{
        for(bool usb:{false,true})for(int i=1;i<=10;++i){Probe p(usb);p.nack=i;CHECK(p.run()==Result::ReadError);}
    });
    test("profile drift and PMU reset reject both paths",[]{
        for(bool usb:{false,true})for(auto i:{3,4,5,6,7,20}){
            Probe p(usb);p.reg[i]^=i==6?4:i==20?8:i==7?32:i==3?16:1;
            CHECK(p.run()==Result::Unexpected);
        }
    });
    test("OTG, contradictory status, source or inhibit changes reject probe",[]{
        for(bool usb:{false,true}){
            for(int i:{9,10}){Probe p(usb);p.flip=i;CHECK(p.run()==Result::Unexpected);}
            Probe p(usb);p.reg[3]|=32;CHECK(p.run()==Result::Unexpected);
            Probe q(usb);q.reg[11]^=4;CHECK(q.run()==Result::Unexpected);
        }
    });
    test("PHOTO wake never captures until release and new press",[]{
        ShutterButton b;b.begin(0,true,true);
        CHECK(b.tick(50,true,false)==ShutterButtonEvent::None);
        b.tick(51,false,false);CHECK(b.tick(86,false,false)==ShutterButtonEvent::None);
        b.tick(100,true,false);CHECK(b.tick(136,true,false)==ShutterButtonEvent::Capture);
    });
    test("PHOTO originating in dark remains wake-only after display recovers",[]{
        ShutterButton b;b.begin(0,false,false);
        b.tick(10,true,true);CHECK(b.tick(45,true,false)==ShutterButtonEvent::WakeDisplay);
    });
}

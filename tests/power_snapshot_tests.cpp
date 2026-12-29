#include "mylo/power_snapshot.hpp"
#include "sleep_power.hpp"
#include "test.hpp"
#include <array>
#include <vector>
using namespace mylo::powertrace;
using mylo::sleep_power::Result;
struct Fake {
    std::array<std::uint8_t,21> regs{};
    std::vector<unsigned> reads;
    unsigned fail=255;
    explicit Fake(bool usb=false) {
        regs[20]=12;regs[3]=10;regs[4]=2;regs[6]=0x42;regs[7]=0x8d;regs[8]=0x3c;
        if(usb){regs[17]=0x98;regs[11]=0xa6;}
    }
    bool read(unsigned a,std::uint8_t& v){
        reads.push_back(a); CHECK(a!=0x0c);
        if(a==fail)return false;
        v=regs.at(a);return true;
    }
    Result run(Snapshot& s,bool usb_only){
        return mylo::sleep_power::inspect([&](auto a,auto& v){return read(a,v);},&s,usb_only);
    }
};
int main(){
    test("A includes all requested registers and never reads the fault latch",[]{
        Fake f; Snapshot s;CHECK(f.run(s,false)==Result::Battery);
        CHECK(s.complete());CHECK(s.regs[3]==10&&s.regs[8]==0x3c&&s.has(17));CHECK(!s.has(12));
        CHECK(f.reads.size()==11&&f.reads[8]==8&&f.reads.back()==17);
    });
    test("battery timer probe keeps existing read count",[]{
        Fake f;Snapshot s;CHECK(f.run(s,true)==Result::Battery);
        CHECK(!s.has(8)&&f.reads.size()==10);
    });
    test("USB timer B completes profile before any writes when off",[]{
        Fake f(true);Snapshot s;CHECK(f.run(s,true)==Result::Usb);
        CHECK(s.complete()&&s.regs[11]==0xa6&&s.regs[17]==0x98&&f.reads.size()==11);
    });
    test("unexpected raw CHG yields partial B evidence without extra reads",[]{
        Fake f(true);Snapshot s;f.regs[3]|=0x10;
        CHECK(f.run(s,true)==Result::Unexpected);CHECK(s.has(3)&&!s.has(8));
        CHECK(s.regs[3]&0x10);CHECK(!s.complete());
    });
    test("diagnostic REG08 NACK marks missing sample and is never retried",[]{
        Fake f(true);Snapshot s;f.fail=8;
        CHECK(f.run(s,true)==Result::Usb);CHECK(!s.complete());CHECK(s.read_error==8);
        CHECK(f.reads.size()==11);
    });
    test("original I2C error remains a failed probe, never a fake zero",[]{
        Fake f(true);Snapshot s;f.fail=5;
        CHECK(f.run(s,true)==Result::ReadError);
        CHECK(s.has(4)&&!s.has(5)&&s.read_error==5);
    });
    test("register changes after extra read stop classification",[]{
        Fake f(true);Snapshot s;auto read=[&](auto a,auto& v){
            if(a==8)f.regs[3]|=0x10;
            return f.read(a,v);
        };
        CHECK(mylo::sleep_power::inspect(read,&s,true)==Result::Unexpected);
    });
    test("RTC integrity detects torn data and distinct cycle",[]{
        Record r;CHECK(!valid(r));r.cycle=12;r.a.phase=Phase::BeforeSleep;
        r.a.set(6,0x42);
        r.a.us=0x100000000ULL;r.a.fault_history=0x20;r.a.fault_valid=true;
        r.b.phase=Phase::TimerPreWrite;r.b.set(3,10);r.c.phase=Phase::AfterInit;
        seal(r);CHECK(valid(r));auto c=r;c.b.regs[3]^=0x10;CHECK(!valid(c));
        c=r;c.cycle++;CHECK(!valid(c));c=r;c.a.us++;CHECK(!valid(c));
        c=r;c.a.fault_history^=1;CHECK(!valid(c));c=r;c.tag=0;CHECK(!valid(c));
    });
    test("passive B locks before first write and never consumes FAULT",[]{
        Snapshot s;PassiveRead p(&s);p.read(3,true,10);p.read(12,true,0xee);
        p.read(5,false,0);p.read(6,false,0);
        p.before_write();p.read(4,true,2);p.read(3,true,26);
        CHECK(s.has(3)&&s.regs[3]==10&&!s.has(12)&&!s.has(4)&&s.read_error==5);
    });
    test("C copies only known initialized values and sole owner latch evidence",[]{
        mylo::PowerRegisters r{};r.values[3]=10;r.values[8]=0x3c;r.values[12]=0xee;r.fault_history=0x80;
        auto s=after_init(r,42);CHECK(!s.complete()&&!s.fault_valid&&s.fault_history==0x80);
        r.valid=r.faults_valid=true;r.fault_current=0x10;s=after_init(r,43);
        CHECK(s.complete()&&!s.has(12)&&s.us==43&&s.fault_valid&&s.fault_history==0x80&&s.fault_current==0x10);
    });
}

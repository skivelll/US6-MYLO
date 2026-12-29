#include "mylo/idle_trace.hpp"
#include "test.hpp"
#include <vector>
#include <string>
#include "mylo/power_policy.hpp"
using namespace mylo::idle;
struct Sink { std::vector<std::uint8_t> bytes; void write(const std::uint8_t* p,std::size_t n){bytes.insert(bytes.end(),p,p+n);} };
int main() {
    test("export survives wrap and retries queue pressure",[] {
        TraceRing<2> r;r.push(TraceRecord{1});r.push(TraceRecord{2});
        TraceExport<2> e;e.start(r);r.push(TraceRecord{3});
        struct Queue {
            std::size_t space=0;bool fail=true;std::string bytes;
            std::size_t availableForWrite(){return space;}
            std::size_t write(const std::uint8_t* b,std::size_t n){
                if(fail)return 0;
                bytes.append(reinterpret_cast<const char*>(b),n);return n;
            }
        } q;
        e.tick(q,true);q.space=4096;e.tick(q,true);q.fail=false;e.tick(q,true);
        CHECK(q.bytes.find("t=1 ")!=std::string::npos);
        CHECK(q.bytes.find("t=2 ")==std::string::npos);
        e.tick(q,true);CHECK(q.bytes.find("t=2 ")!=std::string::npos);
        auto done=q.bytes;e.tick(q,true);e.start(r);e.tick(q,false);e.tick(q,true);
        CHECK(done==q.bytes);
        char small[8];CHECK(r.format(0,small,sizeof small)==0);
    });
    test("ring keeps newest records and bounds memory",[] {
        TraceRing<3> ring;
        for(std::uint32_t i=0;i<5;++i) ring.push(TraceRecord{i});
        CHECK(ring.size()==3); CHECK(ring.dropped()==2); CHECK(ring.at(0).at==2); CHECK(ring.at(2).at==4);
    });
    test("dump is readable and does not mutate history",[] {
        TraceRing<2> ring; ring.push(TraceRecord{42,45000,4,2,3,0,4,5,7});
        Sink sink; CHECK(ring.dump(sink)==1); CHECK(ring.size()==1); CHECK(sink.bytes.size()>20);
    });
    test("format resumes one record at a time without mutating the ring",[] {
        TraceRing<2> ring;ring.push(TraceRecord{7});ring.push(TraceRecord{8});
        char first[128],second[128];
        const auto n1=ring.format(0,first,sizeof first),n2=ring.format(1,second,sizeof second);
        CHECK(n1>0&&n2>0);CHECK(std::string(first).find("t=7")!=std::string::npos);
        CHECK(std::string(second).find("t=8")!=std::string::npos);CHECK(ring.size()==2);
        CHECK(ring.format(2,first,sizeof first)==0);
    });
    test("valid touch counts as activity independently of coordinate mapping",[] {
        Policy policy;Inputs in;in.power.available=true;in.power.adc_valid=true;
        in.power.source=mylo::PowerSource::Battery;in.power.voltage_is_battery=true;
        in.power.battery_voltage_valid=true;in.power.charge_inhibited=true;
        in.user=false;policy.update(1000,in);
        in.user=true;policy.update(2000,in);
        in.user=false;CHECK(policy.inactivity_ms(2001)==1);
    });
}

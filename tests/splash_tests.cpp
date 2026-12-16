#include "mylo/splash.hpp"
#include "test.hpp"
#include <vector>
using namespace mylo::splash;
int main(){
    std::vector<std::uint8_t> b(size);
    std::vector<std::uint16_t> p(count);
    std::memcpy(b.data(),"MYS1",4);
    b[9]=0xf8;b[size-6]=31;
    auto seal=[&](unsigned ms){
        b[4]=ms&255;b[5]=ms>>8;
        auto c=crc(b.data(),size-4);
        for(unsigned i=0;i<4;++i)b[size-4+i]=c>>(8*i);
    };
    test("splash_rgb565_duration_limits",[&]{
        for(auto ms:{300u,3000u}){
            seal(ms);
            CHECK(decode(b.data(),size,p.data(),count)==ms);
            CHECK(p.front()==0xf800&&p.back()==31);
        }
    });
    test("splash_reject_invalid_without_drawing",[&]{
        p.front()=42;
        for(auto ms:{0,299,3001,65535}){
            seal(ms);CHECK(!decode(b.data(),size,p.data(),count));
        }
        seal(800);
        CHECK(!decode(b.data(),size-1,p.data(),count));
        CHECK(!decode(b.data(),size,p.data(),count-1));
        b[100]^=1;CHECK(!decode(b.data(),size,p.data(),count));
        b[3]='2';seal(800);CHECK(!decode(b.data(),size,p.data(),count));
        CHECK(p.front()==42);
    });
}

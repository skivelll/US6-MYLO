#include "mylo/medium_arbiter.hpp"
#include "test.hpp"
using namespace mylo::medium;
using namespace mylo::medium::volume;
static const MediumId a{{1},{2},{3},{4}},b{{1},{5},{3},{6}};
static void exclusive(Arbiter& v,Token& t){
    CHECK(v.attach(a,true)&&v.admit(true)&&v.drain(Mode::Exclusive,1,8));
    CHECK(v.finishDrain(2,true)&&v.acquire(Mode::Exclusive,8,{1},t));
}
int main(){
    test("Readers drain; MSC cannot write or return without fresh mount",[]{
        Arbiter v; Token r[5]{},t;Transfer x;
        CHECK(v.attach(a,true)&&v.acquire(Mode::ProbeRO,1,{},t));
        CHECK(!v.admit(true)&&!v.begin(t,a,true,1,2,x));
        CHECK(v.release(t)&&v.admit(true));
        for(unsigned i=0;i<4;i++)CHECK(v.acquire(Mode::SharedRO,i+1,{},r[i]));
        CHECK(!v.acquire(Mode::SharedRO,5,{},r[4]));
        CHECK(v.begin(r[0],a,false,1,10,x)&&!v.release(r[0]));
        CHECK(v.drain(Mode::MSC,2,12)&&!v.drain(Mode::Sleep,2,12));
        CHECK(!v.pin(r[1],a)&&!v.finishDrain(3,true));
        CHECK(v.complete(x,a,5,true));
        for(unsigned i=0;i<4;i++)CHECK(v.release(r[i]));
        CHECK(!v.finishDrain(6,false)&&v.finishDrain(7,true));
        t={};x={};CHECK(v.acquire(Mode::MSC,9,{},t)&&!v.begin(t,a,true,7,10,x));
        CHECK(v.begin(t,a,false,7,10,x)&&v.drain(Mode::Detached,7,15));
        CHECK(!v.finishDrain(7,true)&&v.complete(x,a,8,true)&&v.release(t));
        CHECK(v.finishDrain(9,true)&&!v.attach(a,true)&&v.attach(b,true));
        CHECK(!v.admit(false)&&v.mode()==Mode::Blocked);
    });
    test("Concurrent handles, stale completions, sleep and exhausted IDs",[]{
        Arbiter v;Token t,u;exclusive(v,t);Transfer x,y;
        CHECK(!v.acquire(Mode::Exclusive,9,{2},u)&&!v.acquire(Mode::Exclusive,8,{1},u));
        CHECK(v.begin(t,a,true,3,9,x)&&!v.begin(t,a,true,4,9,y));
        CHECK(v.complete(x,a,4,true)&&v.begin(t,a,true,5,9,y));
        CHECK(!v.complete(x,a,6,true)&&v.busy()&&v.complete(y,a,7,true));
        CHECK(v.release(t)&&!v.acquire(Mode::Exclusive,9,{2},u));
        CHECK(v.drain(Mode::ProbeRO,8,10)&&v.finishDrain(9,true)&&v.admit(true));
        CHECK(v.acquire(Mode::SharedRO,8,{},u)&&!v.release(t)&&v.release(u));
        CHECK(v.drain(Mode::Sleep,10,12)&&v.finishDrain(11,true));
        CHECK(!v.attach(a,true)&&v.attach(b,true));
        Arbiter full(UINT64_MAX-1);t={};exclusive(full,t);x={};
        CHECK(!full.begin(t,a,true,3,9,x)&&full.reason()==Reason::Exhausted);
    });
    test("Timeout cannot release DMA, late ACK cannot revive owner",[]{
        Arbiter v;Token t,u;exclusive(v,t);Transfer x;
        CHECK(v.begin(t,a,true,3,6,x));v.tick(6);
        CHECK(v.reason()==Reason::Timeout&&!v.attach(b,true)&&!v.release(t));
        CHECK(!v.complete(x,a,9,true)&&!v.attach(b,false)&&v.attach(b,true));
        CHECK(!v.pin(t,b)&&v.admit(true)&&v.acquire(Mode::SharedRO,8,{},u));
        CHECK(v.drain(Mode::Sleep,10,12)&&!v.finishDrain(12,true)&&v.mode()==Mode::Blocked);
    });
    test("Swap before pin, before write, inside driver, after I/O and before close",[]{
        for(int when=0;when<5;++when){
            Arbiter v;Token t;exclusive(v,t);Transfer x;
            int writtenB=0;MediumId live=when==0?b:a;
            if(v.pin(t,live)){
                if(when==1)live=b;
                if(v.begin(t,live,true,3,7,x)){
                    if(when==2)live=b;
                    // A fenced driver checks its immutable binding at the actual side effect.
                    bool delivered=live==x.token.card;
                    if(delivered&&live==b)++writtenB;
                    if(when==3)live=b;
                    CHECK(v.complete(x,live,4,delivered)==(when==4));
                    if(when==4)CHECK(!v.pin(t,b));
                }
            }
            CHECK(!writtenB&&v.mode()==Mode::Blocked&&!v.release(t));
        }
        Arbiter weak;Token t;exclusive(weak,t);Transfer x;
        CHECK(weak.begin(t,a,true,3,9,x));
        unsigned sectors[2]{};unsigned current=1;++sectors[current];
        CHECK(!weak.complete(x,b,4,true)&&sectors[1]==1);
    });
    test("Failed I/O, untrusted mount and duplicate writer refuse admission",[]{
        Arbiter v;Token t;Transfer x;
        CHECK(!v.attach({},true)&&v.attach(a,true));
        CHECK(!v.drain(Mode::Exclusive,0,1)&&v.admit(true));
        CHECK(v.drain(Mode::Exclusive,0,2)&&v.finishDrain(1,true));
        CHECK(!v.acquire(Mode::Exclusive,7,{},t)&&v.acquire(Mode::Exclusive,7,{1},t));
        auto altered=t;altered.operation[0]++;
        CHECK(!v.begin(altered,a,true,1,8,x)&&!v.release(altered));
        CHECK(v.begin(t,a,true,2,8,x));
        CHECK(!v.complete(x,a,3,false)&&v.mode()==Mode::Blocked);
        CHECK(!v.attach(a,true)&&v.attach(b,true)&&!v.pin(t,b));
    });
}

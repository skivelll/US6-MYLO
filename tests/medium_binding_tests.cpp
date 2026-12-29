#include "mylo/medium_binding.hpp"
#include "test.hpp"
#include <vector>
using namespace mylo::medium;
struct Spi {
    std::vector<Byte> input,tx;
    unsigned deadline=10000;
    bool expired()const{return tx.size()>=deadline;}
    Byte transfer(Byte b){auto n=tx.size();tx.push_back(b);return n<input.size()?input[n]:0xff;}
    Spi(){
        input.assign(7,0xff);input.push_back(0);input.push_back(0xfe);
        Cid c{3,83,68,65,66,67,68,69,33,1,2,3,4,1,2};
        c.back()=crc7(c.data(),15);input.insert(input.end(),c.begin(),c.end());
        input.push_back(crc16(c)>>8);input.push_back(Byte(crc16(c)));
    }
};
struct Fake {
    Blob slots[2]{};
    bool present[2]{},failRead=false,failWrite=false,lostAck=false,tear=false;
    unsigned writes=0;
    Read read(unsigned i,Blob& b){
        if(failRead)return Read::Error;
        b=slots[i];return present[i]?Read::Ok:Read::Missing;
    }
    bool write(unsigned i,const Blob& b){
        ++writes;if(failWrite)return false;
        slots[i]=b;present[i]=true;
        if(tear)slots[i][42]^=1;
        return !lostAck;
    }
};
int main(){
    test("SPI CMD10 and known CRC fixtures",[]{
        const Byte cmd0[]={0x40,0,0,0,0};CHECK(crc7(cmd0,5)==0x95);
        Cid v{};v.fill(0xff);CHECK(crc16(v)==0x0041);
        Spi s;Cid c;CHECK(readCid(s,c));CHECK(s.tx[1]==0x4a&&c[0]==3);
    });
    test("busy R1 token deadline corrupt CID and CRC16",[]{
        for(int i:{0,7,8,13,24,26,-1}){
            Spi s;if(i<0)s.deadline=9;else s.input[i]^=2;
            Cid c{1};CHECK(!readCid(s,c)&&c==Cid{});
        }
        Spi s;s.input.resize(8);Cid c;CHECK(!readCid(s,c)&&s.tx.size()==4104);
    });
    Binding a{{1},{2},{3},{4},{5},31,7};Id mount{9};
    test("remount twice verifies read-only and release is idempotent",[&]{
        Fake f;Ledger<Fake> l(f);
        CHECK(l.bind(a)==Result::Ok&&l.bind(a)==Result::Ok&&f.writes==1);
        Ledger<Fake> restarted(f);
        CHECK(restarted.verify(a,a.medium,mount,true)==Result::Ok);
        CHECK(restarted.verify(a,a.medium,Id{10},true)==Result::Ok&&f.writes==1);
        CHECK(restarted.release(a)==Result::Ok&&l.release(a)==Result::Ok&&f.writes==2);
        CHECK(l.verify(a,a.medium,mount,true)==Result::WrongCard);
        CHECK(l.bind(a)==Result::Recovery);
        auto b=a;b.operation[0]++;b.firstSeq+=2;
        CHECK(l.bind(b)==Result::Ok&&l.release(a)==Result::Recovery);
        CHECK(l.release(b)==Result::Ok&&f.writes==4);
    });
    test("clone missing proof stale mount and owner mismatch",[&]{
        Fake f;Ledger<Fake> l(f);
        CHECK(l.verify(a,a.medium,mount,true)==Result::WrongCard);
        CHECK(l.bind(a)==Result::Ok);
        CHECK(l.verify(a,Digest{42},mount,true)==Result::WrongCard);
        CHECK(l.verify(a,a.medium,a.originMount,true)==Result::WrongCard);
        CHECK(l.verify(a,a.medium,mount,false)==Result::WrongCard);
        for(int i=0;i<6;++i){
            auto b=a;
            if(i==0)b.operation[0]++;
            if(i==1)b.intent[0]++;
            if(i==2)b.source[0]++;
            if(i==3)b.number++;
            if(i==4)b.firstSeq++;
            if(i==5)b.originMount[0]++;
            CHECK(l.verify(b,b.medium,mount,true)==Result::WrongCard);
            CHECK(l.bind(b)==Result::Busy);
        }
        CHECK(f.writes==1);
    });
    test("NVS faults lost ACK and interrupted release",[&]{
        Fake f;Ledger<Fake> l(f);
        f.failRead=true;CHECK(l.bind(a)==Result::Io&&f.writes==0);f.failRead=false;
        f.failWrite=true;CHECK(l.bind(a)==Result::Io);f.failWrite=false;
        f.lostAck=true;CHECK(l.bind(a)==Result::Io);f.lostAck=false;
        CHECK(l.bind(a)==Result::Ok&&f.writes==2);
        f.tear=true;CHECK(l.release(a)==Result::Recovery);
        CHECK(l.verify(a,a.medium,mount,true)==Result::Recovery&&f.writes==3);
    });
    test("all byte corruptions and lost first slot block subsequent operation",[&]{
        Fake f;Ledger<Fake> l(f);CHECK(l.bind(a)==Result::Ok&&l.release(a)==Result::Ok);
        for(auto& slot:f.slots)for(auto& b:slot){
            b^=1;CHECK(l.release(a)==Result::Recovery);b^=1;
        }
        f.present[1]=false;CHECK(l.release(a)==Result::Recovery&&f.writes==2);
    });
}

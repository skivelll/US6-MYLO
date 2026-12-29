#include "test.hpp"
#include "../src/album_files.hpp"
#include "mylo/capture_write.hpp"
#include "mylo/edit_view.hpp"
#include <map>
using namespace mylo;
using std::string;
using Tree=std::map<string,string>;
static const string prefix=string(revision::directory)+"MYLO_000031";
static const string original=prefix+".JPG",marker=prefix+".CAP",edit=prefix+"_EDIT_0001.JPG";
static const string raw("\xff\xd8X\xff\xd9",5),jpeg("\xff\xd8Y\xff\xd9",5);
struct Loss{};
struct Disk {
    Tree t{{"other","keep"},{revision::identity,string(32,'a')}};
    bool fault=false,unlinked=false;
    int afterDrop=0,hit=0;
    int step=0,cut=0,mode=0;
    bool has(const string& p){
        if(unlinked&&p==marker&&afterDrop==2){hit=2;fault=true;return false;}
        return t.count(p);
    }
    string text(const string& p){return has(p)?t.at(p):"";}
    string digest(const uint8_t* b,size_t n){return revision::digest_bytes(b,n);}
    string hash(const string& p){
        auto s=text(p);return digest(reinterpret_cast<const uint8_t*>(s.data()),s.size());
    }
    string key(){return string(32,'b');}
    bool listed(unsigned n,bool expected,bool staged=false){
        CHECK(n==31);
        if(unlinked&&afterDrop>=3){hit=afterDrop;return false;}
        if(has(original+".TMP")!=staged)return false;
        for(const auto& v:t)if(shot::residue(v.first)&&v.first!=marker&&v.first!=original+".TMP")return false;
        return has(marker)==expected;
    }
    bool conflict(unsigned n){return !listed(n,false);}
    bool event(){
        if(++step!=cut)return true;
        if(mode==0)throw Loss{};
        return false;
    }
    bool put(const string& p,const uint8_t* b,size_t n){
        CHECK(!has(p));
        if(!event())return false;
        t[p]=string(reinterpret_cast<const char*>(b),n);
        if(event())return true;
        if(mode==2){t[p].pop_back();return true;}
        return false;
    }
    bool move(const string& a,const string& b){
        CHECK(has(a)&&!has(b));
        if(!event())return false;
        t[b]=t.at(a);t.erase(a);
        return event();
    }
    bool drop(const string& p){
        CHECK(p==marker&&has(p));
        if(!event())return false;
        t.erase(p);unlinked=true;
        if(afterDrop==1){hit=1;return false;}
        return event();
    }
};
using Tx=shot::CaptureWrite<Disk>;
static const uint8_t* bytes(const string& s){return reinterpret_cast<const uint8_t*>(s.data());}
static bool save(Disk& d,bool withDate,bool withCopy){
    Tx tx(d,31);
    if(!tx.begin(bytes(raw),raw.size()))return false;
    if(withDate&&!tx.stamp("2026-12-20"))return false;
    if(withCopy&&!tx.copy(bytes(jpeg),jpeg.size(),"null"))return false;
    return tx.finish();
}
int main(){
    test("legacy R3 gallery filenames remain accepted",[]{
        for(const char* name:{"MYLO_000001.JPG","MYLO_000001.JPG.date","MYLO_000001_EDIT_0001.JPG","MYLO_000001_EDIT_0001.JPG.date","MYLO_000001.M02"}){
            CHECK(mylo::reserved_number(name)==1);
            CHECK(!mylo::shot::residue(name));
        }
        CHECK(!mylo::shot::residue("MYLO_000001_EDIT_0002.JPG"));
    });
    test("All capture cuts preserve prior bytes, or retain CAP/TMP and refuse admission",[]{
        unsigned cuts=0;
        for(bool id:{false,true})for(bool date:{false,true})for(bool copy:{false,true}){
            Disk start;if(!id)start.t.erase(revision::identity);
            auto goal=start;CHECK(save(goal,date,copy)&&goal.listed(31,false));
            CHECK(goal.text(original)==raw&&goal.has(edit)==copy);
            if(copy){
                revision::Transaction<Disk> inspect(goal,31);bool oriented=false;
                CHECK(revision::verify_edit(inspect,bytes(jpeg),jpeg.size(),oriented));
            }
            for(int i=1;i<=goal.step;i++)for(int mode=0;mode<3;mode++){
                auto d=start;d.cut=i;d.mode=mode;
                bool ok=false;
                try{ok=save(d,date,copy);}catch(Loss&){}
                ++cuts;CHECK(d.step>=i);
                for(const auto& item:start.t)CHECK(d.text(item.first)==item.second);
                if(d.has(original))CHECK(d.text(original)==raw);
                if(d.has(edit))CHECK(d.text(edit)==jpeg);
                if(ok)CHECK(d.t==goal.t);
                auto frozen=d.t;
                if(d.listed(31,false)){
                    auto expected=start.t;
                    if(!id&&d.has(revision::identity))expected[revision::identity]=string(32,'b');
                    CHECK(d.t==expected||d.t==goal.t);
                }else{
                    CHECK(!save(d,date,copy)&&d.t==frozen);
                }
            }
        }
        std::cout<<"cuts="<<cuts<<'\n';
    });
    test("Lost CAP unlink ACK, stat and final scan failures block a new mount",[]{
        for(int failure=1;failure<=4;++failure){
            Disk d;d.afterDrop=failure;
            CHECK(!save(d,true,true)&&d.hit==failure&&!d.t.count(marker));
            Disk boot;boot.t=d.t;
            CHECK(!boot.listed(31,false)&&!save(boot,false,false)&&boot.t==d.t);
            CHECK(boot.text(original+".TMP")==raw&&!boot.has(original));
        }
    });
    test("Final rename without ACK exposes only the verified complete group",[]{
        Disk goal;CHECK(save(goal,true,true));
        Disk d;d.cut=goal.step;d.mode=1;
        CHECK(!save(d,true,true)&&d.t==goal.t&&!d.has(marker)&&!d.has(original+".TMP"));
        Disk boot;boot.t=d.t;CHECK(boot.listed(31,false));
        CHECK(!save(boot,true,true)&&boot.t==goal.t);
    });
    test("Occupied roles, stale identity and post-rename corruption retain evidence",[]{
        for(auto suffix:{".JPG",".CAP",".TXN",".TMP",".old",".NeW",".M02","_EDIT_0001.JPG",".JPG.date"}){
            Disk d;d.t[prefix+suffix]="other";auto old=d.t;CHECK(!save(d,true,true)&&d.t==old);
        }
        for(auto p:{original,marker,string(revision::identity)}){
            Disk d;Tx tx(d,31);CHECK(tx.begin(bytes(raw),raw.size()));
            d.t[p]="foreign";auto old=d.t;CHECK(!tx.finish()&&d.t==old);
        }
    });
    test("Revoke during callback, worker after timeout, duplicate callback denied",[]{
        shot::ReaderGate gate;
        {
            shot::ReaderGate::Lease first(gate),second(gate);CHECK(first.ok&&!second.ok);
            gate.pending=true;gate.revoked=true;CHECK(!gate.idle());
        }
        CHECK(!gate.idle());gate.pending=false;CHECK(gate.idle());
        shot::ReaderGate::Lease after(gate);CHECK(!after.ok);
    });
}

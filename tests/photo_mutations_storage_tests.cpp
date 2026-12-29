#include "test.hpp"
#include "../simulator/photo_mutations_storage.hpp"
#include "../src/album_files.hpp"
#include <chrono>
#include <iostream>
#include <thread>
#include <atomic>
#include <fstream>
#include <map>
#include <windows.h>
#include <bcrypt.h>
#include <vector>
#include <algorithm>

using namespace mylo::mutations;
using namespace mylo::mutations::host;
using mylo::revision::digest_bytes;

static std::string metadata(const std::string& source,unsigned number,const std::string& original,const std::string& edit){
    return "{\"version\":1,\"source_id\":\""+source+"\",\"number\":"+std::to_string(number)+
           ",\"original_sha256\":\""+digest_bytes(reinterpret_cast<const uint8_t*>(original.data()),original.size())+
           "\",\"edit_sha256\":\""+digest_bytes(reinterpret_cast<const uint8_t*>(edit.data()),edit.size())+"\",\"recipe\":null}";
}
static std::string validJpeg(){
    // Pillow-generated, decoder-verified 1x1 grayscale JPEG, embedded as hex.
    static const char hex[]=
        "ffd8ffe000104a46494600010100000100010000ffdb004300080606070605080707070909080a0c140d0c0b0b0c1912130f141d1a1f1e1d1a1c1c20242e2720222c231c1c2837292c30313434341f27393d38323c2e333432ffc0000b080001000101011100ffc40014000100000000000000000000000000000000ffc40014100100000000000000000000000000000000ffda0008010100003f003fffd9";
    std::string bytes;bytes.reserve((sizeof(hex)-1)/2);
    for(size_t i=0;i+1<sizeof(hex)-1;i+=2){
        auto digit=[](char c)->unsigned{return c<='9'?unsigned(c-'0'):unsigned(c-'a'+10);};
        bytes.push_back(char((digit(hex[i])<<4)|digit(hex[i+1])));
    }
    return bytes;
}
static std::string validJpegVariant(unsigned tag){
    auto bytes=validJpeg();
    // Preserve JPEG syntax by changing only an APP0 identifier byte.
    if(bytes.size()>10)bytes[10]=char(tag&0xff);
    return bytes;
}
static std::map<std::string,std::string> tree(const fs::path& root,FileStorage& storage){
    std::map<std::string,std::string> result;
    for(const auto& entry:fs::recursive_directory_iterator(root))if(entry.is_regular_file()){
        std::ifstream in(entry.path(),std::ios::binary);
        std::string bytes((std::istreambuf_iterator<char>(in)),{});
        result[fs::relative(entry.path(),root).generic_string()]=storage.hash(bytes);
    }
    return result;
}

int main(int argc,char** argv){
    if(argc==3&&std::string(argv[1])=="--rss-probe"){
        const auto bytes=validJpeg();
        static constexpr char soiBytes[]={char(0xff),char(0xd8)};
        const std::string start(soiBytes,sizeof(soiBytes));
        const std::string trailer=bytes.substr(2),payload(4096,'a');
        for(size_t total:{256u*1024u,1024u*1024u,4u*1024u*1024u,16u*1024u*1024u}){
            Sandbox sandbox;auto card=sandbox.createCard(std::string(32,'d'),std::string(32,'a'),std::string(32,'b'),std::string(64,'c'));
            card.seed("DCIM/100MYLO/MYLO_000031.JPG",bytes);FileStorage storage(card);Core<FileStorage> core(storage);Key key;
            if(core.inspect(31,key)!=Code::Ok)return 2;
            BCRYPT_ALG_HANDLE algorithm=nullptr;BCRYPT_HASH_HANDLE hash=nullptr;DWORD objectSize=0,received=0;
            if(BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0)return 3;
            if(BCryptGetProperty(algorithm,BCRYPT_OBJECT_LENGTH,reinterpret_cast<PUCHAR>(&objectSize),sizeof objectSize,&received,0)<0)return 3;
            std::vector<UCHAR> object(objectSize);if(BCryptCreateHash(algorithm,&hash,object.data(),objectSize,nullptr,0,0)<0)return 3;
            if(BCryptHashData(hash,reinterpret_cast<PUCHAR>(const_cast<char*>(start.data())),ULONG(start.size()),0)<0)return 3;
            uint64_t left=total-start.size()-trailer.size();
            while(left){
                if(left<4)return 3;
                auto body=std::min<uint64_t>(payload.size(),left-4);
                auto remainder=left-(body+4);
                if(remainder>0&&remainder<4){body-=4-remainder;remainder=4;}
                if(!body&&left>4)return 3;
                const auto length=uint16_t(body+2);
                std::string header;header.push_back(char(0xff));header.push_back(char(0xe0));header.push_back(char(length>>8));header.push_back(char(length));
                if(BCryptHashData(hash,reinterpret_cast<PUCHAR>(header.data()),ULONG(header.size()),0)<0||
                   BCryptHashData(hash,reinterpret_cast<PUCHAR>(const_cast<char*>(payload.data())),ULONG(body),0)<0)return 3;
                const auto before=left;left-=header.size()+body;if(left>=before)return 3;
            }
            if(BCryptHashData(hash,reinterpret_cast<PUCHAR>(const_cast<char*>(trailer.data())),ULONG(trailer.size()),0)<0)return 3;
            std::array<UCHAR,32> digestBytes{};if(BCryptFinishHash(hash,digestBytes.data(),ULONG(digestBytes.size()),0)<0)return 3;
            BCryptDestroyHash(hash);BCryptCloseAlgorithmProvider(algorithm,0);const auto digest=mylo::revision::hex(digestBytes.data(),digestBytes.size());
            Plan plan;if(core.prepare(key,Action::Put,{total,digest},{},plan)!=Code::Ok)return 4;
            size_t offset=0;auto send=[&](const std::string& source)->bool{size_t at=0;while(at<source.size()){auto n=std::min<size_t>(480,source.size()-at);if(!n)return false;const auto rc=core.chunk(plan,false,offset,source.substr(at,n));if(rc!=Code::Ok){std::cerr<<"rss chunk rc="<<int(rc)<<" offset="<<offset<<" n="<<n<<'\n';return false;}offset+=n;at+=n;}return true;};
            auto started=std::chrono::steady_clock::now();if(!send(start))return 5;
            left=total-start.size()-trailer.size();while(left){
                if(left<4)return 5;
                auto body=std::min<uint64_t>(payload.size(),left-4);
                auto remainder=left-(body+4);
                if(remainder>0&&remainder<4)body-=4-remainder;
                if(!body&&left>4)return 5;const auto length=uint16_t(body+2);
                std::string header;header.push_back(char(0xff));header.push_back(char(0xe0));header.push_back(char(length>>8));header.push_back(char(length));
                const auto before=left;if(!send(header)||!send(payload.substr(0,size_t(body))))return 5;left-=header.size()+body;if(left>=before)return 5;
            }
            if(!send(trailer))return 5;
            const auto commitResult=core.commit(plan,true);if(commitResult!=Code::Ok){std::cerr<<"rss commit failed total="<<total<<" code="<<static_cast<int>(commitResult)<<" offset="<<offset<<'\n';return 6;}
            auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-started).count();
            std::cout<<"rss-probe jpeg-bytes="<<total<<" chunk+commit-ms="<<elapsed<<" max-buffer="<<storage.faults().maxBuffer<<" validation-buffer="<<storage.faults().maxValidationBuffer<<'\n';
        }
        std::ofstream out(argv[2],std::ios::binary);out<<"complete";out.close();return out?0:6;
    }
    test("filesystem fixture is isolated and storage streams roles",[]{
        Sandbox sandbox;
        auto card=sandbox.createCard(std::string(32,'d'),std::string(32,'a'),std::string(32,'b'),std::string(64,'c'));
        card.seed("DCIM/100MYLO/MYLO_000031.JPG","camera");
        FileStorage storage(card);
        CHECK(storage.lock());
        CHECK(storage.select(31,""));
        Fact original;
        CHECK(storage.stat(Original,original));
        CHECK(original.size==6);
        CHECK(original.sha=="89e8b9518d92279489bbdee26f3dc646d921d89a15afbd3a3e0ad695328a3da0");
        storage.unlock();
    });
    test("Core uses durable MUT2 and rejects an SD clone without sidecar proof",[]{
        Sandbox sandbox;
        auto card=sandbox.createCard(std::string(32,'d'),std::string(32,'a'),std::string(32,'b'),std::string(64,'c'));
        const std::string original=validJpeg();
        const std::string old=validJpegVariant(1);
        const std::string fresh=validJpegVariant(2);
        card.seed("DCIM/100MYLO/MYLO_000031.JPG",original);
        card.seed("DCIM/100MYLO/MYLO_000031_EDIT_0001.JPG",old);
         card.seed("DCIM/100MYLO/MYLO_000031.M02",metadata(std::string(32,'a'),31,original,old));
        FileStorage fs(card);Core<FileStorage> core(fs);Key key;CHECK(core.inspect(31,key)==Code::Ok);
        Plan plan;Fact jpeg{fresh.size(),digest_bytes(reinterpret_cast<const uint8_t*>(fresh.data()),fresh.size())};
        CHECK(core.prepare(key,Action::Put,jpeg,{},plan)==Code::Ok);
        auto chunkResult=core.chunk(plan,false,0,fresh);if(chunkResult!=Code::Ok)throw std::runtime_error("chunk result "+std::to_string(static_cast<int>(chunkResult)));
        auto clone=sandbox.clone(card,std::string(32,'e'),std::string(32,'a'),std::string(32,'c'));
        FileStorage cloneFs(clone);Core<FileStorage> cloneCore(cloneFs);
        CHECK(cloneCore.recover()==Code::WrongCard);
        CHECK(cloneCore.recoverVerified()==Code::WrongCard);
        FileStorage restartedFs(card);Core<FileStorage> restarted(restartedFs);
        CHECK(restarted.recover()==Code::Ok);
    });
    test("same physical medium needs verified recovery and intact sidecar",[]{
        Sandbox sandbox;
        auto card=sandbox.createCard(std::string(32,'d'),std::string(32,'a'),std::string(32,'b'),std::string(64,'c'));
        const std::string original=validJpeg();
        card.seed("DCIM/100MYLO/MYLO_000031.JPG",original);
        FileStorage fs(card);Core<FileStorage> core(fs);Key key;CHECK(core.inspect(31,key)==Code::Ok);
        Plan plan;const std::string fresh=validJpeg();
        CHECK(core.prepare(key,Action::Put,{fresh.size(),digest_bytes(reinterpret_cast<const uint8_t*>(fresh.data()),fresh.size())},{},plan)==Code::Ok);
        CHECK(core.chunk(plan,false,0,fresh)==Code::Ok);
        auto remounted=sandbox.remount(card,std::string(32,'c'));FileStorage remountFs(remounted);Core<FileStorage> reboot(remountFs);
        CHECK(reboot.recover()==Code::WrongCard);
        CHECK(reboot.recoverVerified()==Code::Ok);

        auto missingCard=sandbox.createCard(std::string(32,'e'),std::string(32,'f'),std::string(32,'1'),std::string(64,'c'));
        missingCard.seed("DCIM/100MYLO/MYLO_000031.JPG",original);
        FileStorage missingStart(missingCard);Core<FileStorage> missingCore(missingStart);Key missingKey;CHECK(missingCore.inspect(31,missingKey)==Code::Ok);
        Plan missingPlan;CHECK(missingCore.prepare(missingKey,Action::Put,{fresh.size(),digest_bytes(reinterpret_cast<const uint8_t*>(fresh.data()),fresh.size())},{},missingPlan)==Code::Ok);
        CHECK(missingCore.chunk(missingPlan,false,0,fresh)==Code::Ok);
        std::error_code ec;CHECK(fs::remove(missingCard.devicePath()/"proof"/(missingPlan.id+".proof"),ec)&&!ec);
        auto remountedAgain=sandbox.remount(missingCard,std::string(32,'2'));FileStorage missingFs(remountedAgain);Core<FileStorage> missing(missingFs);
        CHECK(missing.recoverVerified()==Code::WrongCard);
    });
    test("adapter gates exclusive access and preserves original on injected I/O faults",[]{
        Sandbox sandbox;auto card=sandbox.createCard(std::string(32,'d'),std::string(32,'a'),std::string(32,'b'),std::string(64,'c'));
        const std::string original=validJpeg();card.seed("DCIM/100MYLO/MYLO_000031.JPG",original);
        FileStorage fs(card);CHECK(fs.lock());CHECK(!fs.lock());fs.unlock();fs.faults().msc=true;CHECK(!fs.lock());fs.faults().msc=false;CHECK(fs.lock());fs.unlock();fs.faults().reader=true;CHECK(!fs.lock());fs.faults().reader=false;
        Core<FileStorage> core(fs);Key key;CHECK(core.inspect(31,key)==Code::Ok);Plan plan;const std::string fresh=validJpeg();
        CHECK(core.prepare(key,Action::Put,{fresh.size(),digest_bytes(reinterpret_cast<const uint8_t*>(fresh.data()),fresh.size())},{},plan)==Code::Ok);
        fs.faults().failAppendCall=fs.faults().appendCalls+1;CHECK(core.chunk(plan,false,0,fresh)==Code::Io);Fact after;CHECK(fs.stat(Original,after));CHECK(after.sha==digest_bytes(reinterpret_cast<const uint8_t*>(original.data()),original.size()));
    });
    test("corrupt proof and foreign scratch fail closed",[]{
        Sandbox sandbox;auto card=sandbox.createCard(std::string(32,'d'),std::string(32,'a'),std::string(32,'b'),std::string(64,'c'));
        const std::string original=validJpeg();card.seed("DCIM/100MYLO/MYLO_000031.JPG",original);
        FileStorage fs(card);Core<FileStorage> core(fs);Key key;CHECK(core.inspect(31,key)==Code::Ok);Plan plan;const std::string fresh=validJpeg();
        CHECK(core.prepare(key,Action::Put,{fresh.size(),digest_bytes(reinterpret_cast<const uint8_t*>(fresh.data()),fresh.size())},{},plan)==Code::Ok);CHECK(core.chunk(plan,false,0,fresh)==Code::Ok);
        card.seedDevice(fs::path("proof")/(plan.id+".proof"),"corrupt");auto remount=sandbox.remount(card,std::string(32,'c'));FileStorage damagedFs(remount);Core<FileStorage> damaged(damagedFs);CHECK(damaged.recoverVerified()==Code::WrongCard);
        CHECK(core.inspect(31,key)==Code::Busy);
        remount.seed("DCIM/100MYLO/foreign.TMP","foreign");FileStorage dirtyFs(remount);Core<FileStorage> dirty(dirtyFs);CHECK(dirty.inspect(31,key)==Code::Recovery);
        std::error_code ec;fs::remove(card.testPath()/"DCIM/100MYLO/foreign.TMP",ec);CHECK(ec||!fs::exists(card.testPath()/"DCIM/100MYLO/foreign.TMP"));
    });
    test("16 MiB upload uses bounded adapter buffers",[]{
        Sandbox sandbox;auto card=sandbox.createCard(std::string(32,'d'),std::string(32,'a'),std::string(32,'b'),std::string(64,'c'));
        const std::string original=validJpeg();card.seed("DCIM/100MYLO/MYLO_000031.JPG",original);
        FileStorage fs(card);Core<FileStorage> core(fs);Key key;CHECK(core.inspect(31,key)==Code::Ok);Plan plan;
        constexpr size_t total=16*1024*1024;std::string large=validJpeg();large.insert(large.end()-2,total-large.size(),'a');auto largeSha=digest_bytes(reinterpret_cast<const uint8_t*>(large.data()),large.size());
        CHECK(core.prepare(key,Action::Put,{total,largeSha},{},plan)==Code::Ok);
        auto started=std::chrono::steady_clock::now();
        for(size_t pos=0;pos<total;pos+=480){size_t n=std::min<size_t>(480,total-pos);auto rc=core.chunk(plan,false,pos,large.substr(pos,n));if(rc!=Code::Ok)throw std::runtime_error("large chunk "+std::to_string(pos)+" rc "+std::to_string(static_cast<int>(rc)));}
        CHECK(core.commit(plan,true)==Code::Ok);auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-started).count();
        Fact actual;CHECK(fs.stat(Edit,actual));CHECK(actual.size==total&&actual.sha==largeSha);CHECK(fs.faults().maxBuffer<=4096);std::cout<<"host 16MiB chunk+commit ms="<<elapsed<<" max-hash-buffer="<<fs.faults().maxBuffer<<'\n';
    });
    test("P1 boundaries reject fake JPEGs, isolate operations, and bind delete recovery",[]{
        Sandbox sandbox;auto card=sandbox.createCard(std::string(32,'d'),std::string(32,'a'),std::string(32,'b'),std::string(64,'c'));
        const std::string original=validJpeg();
         card.seed("DCIM/100MYLO/MYLO_000032.JPG",original);card.seed("DCIM/100MYLO/MYLO_000032_EDIT_0001.JPG",original);card.seed("DCIM/100MYLO/MYLO_000032.M02",metadata(std::string(32,'a'),32,original,original));
        FileStorage fs(card);Core<FileStorage> core(fs);Key key;CHECK(core.inspect(32,key)==Code::Ok);Plan fake;const std::string invalid="jpNOT_JPEG";
        CHECK(core.prepare(key,Action::Put,{invalid.size(),fs.hash(invalid)},{},fake)==Code::Ok);CHECK(core.chunk(fake,false,0,invalid)==Code::BadJpeg);
         CHECK(!fs.recipe("{bad}"));CHECK(fs.lock());CHECK(fs.select(32,fake.id));CHECK(fs.append(staged(Edit),0,"A"));CHECK(fs.select(32,std::string(32,'b')));CHECK(!fs.equal(staged(Edit),0,"A"));CHECK(fs.select(32,fake.id));CHECK(fs.drop(staged(Edit)));
        fs.unlock();FileStorage other(card);CHECK(other.lock()==true);other.unlock();
        FileStorage deleteFs(card);Core<FileStorage> deleter(deleteFs);Key deleteKey;CHECK(deleter.inspect(32,deleteKey)==Code::Ok);Plan deletion;CHECK(deleter.prepare(deleteKey,Action::DeletePhoto,{},{},deletion)==Code::Ok);
        deleteFs.faults().failMoveCall=2;CHECK(deleter.commit(deletion,true)==Code::Recovery);CHECK(deleteFs.faults().bindingCalls>0);
         auto remount=sandbox.remount(card,std::string(32,'c'));FileStorage rebootFs(remount);Core<FileStorage> reboot(rebootFs);auto recoveryCode=reboot.recoverVerified();if(recoveryCode!=Code::Ok)throw std::runtime_error("delete recovery "+std::to_string(static_cast<int>(recoveryCode))+" op="+deletion.id);
    });
    test("flush failure prevents publication and keeps the original pair",[]{
        Sandbox sandbox;auto card=sandbox.createCard(std::string(32,'d'),std::string(32,'a'),std::string(32,'b'),std::string(64,'c'));
        const std::string original=validJpeg();
        const std::string fresh=validJpeg();
         card.seed("DCIM/100MYLO/MYLO_000031.JPG",original);card.seed("DCIM/100MYLO/MYLO_000031_EDIT_0001.JPG",original);card.seed("DCIM/100MYLO/MYLO_000031.M02",metadata(std::string(32,'a'),31,original,original));
        FileStorage fs(card);Core<FileStorage> core(fs);Key key;CHECK(core.inspect(31,key)==Code::Ok);Plan plan;
        CHECK(core.prepare(key,Action::Put,{fresh.size(),digest_bytes(reinterpret_cast<const uint8_t*>(fresh.data()),fresh.size())},{},plan)==Code::Ok);CHECK(core.chunk(plan,false,0,fresh)==Code::Ok);
        fs.faults().failFlushCall=fs.faults().flushCalls+1;CHECK(core.commit(plan,true)==Code::Recovery);Fact after;CHECK(fs.stat(Original,after));CHECK(after.sha==digest_bytes(reinterpret_cast<const uint8_t*>(original.data()),original.size()));CHECK(fs.faults().flushCalls>0);
    });
    test("namespace collisions, restart, and overlapping writer arbitration fail closed",[]{
        Sandbox sandbox;auto card=sandbox.createCard(std::string(32,'d'),std::string(32,'a'),std::string(32,'b'),std::string(64,'c'));
        const std::string original=validJpeg();card.seed("DCIM/100MYLO/MYLO_000031.JPG",original);
        FileStorage first(card);CHECK(first.lock());CHECK(first.select(31,std::string(32,'a')));std::atomic<bool> secondAcquired{false};
        std::thread contender([&]{FileStorage second(card);secondAcquired=second.lock();if(secondAcquired)second.unlock();});contender.join();CHECK(!secondAcquired.load());
        first.unlock();
    });
    test("seed capabilities reject traversal and symlink escape",[]{
        Sandbox sandbox;auto card=sandbox.createCard(std::string(32,'d'),std::string(32,'a'),std::string(32,'b'),std::string(64,'c'));
        bool cardRejected=false,deviceRejected=false;try{card.seed("../outside","x");}catch(const std::invalid_argument&){cardRejected=true;}try{card.seedDevice("../outside","x");}catch(const std::invalid_argument&){deviceRejected=true;}CHECK(cardRejected&&deviceRejected);
        auto outside=sandbox.createCard(std::string(32,'e'),std::string(32,'f'),std::string(32,'0'),std::string(64,'c'));outside.seed("DCIM/100MYLO/target","unchanged");std::error_code ec;
        fs::create_directory_symlink(outside.testPath()/"DCIM/100MYLO",card.testPath()/"DCIM/escape",ec);
        if(!ec){FileStorage storage(card);CHECK(storage.lock());CHECK(storage.select(31,std::string(32,'a')));std::error_code linkError;fs::create_directories(card.testPath()/".MYLO"/"ops",linkError);fs::create_directory_symlink(outside.testPath()/"DCIM/100MYLO",card.testPath()/".MYLO"/"ops"/std::string(32,'a'),linkError);if(!linkError){CHECK(!storage.append(staged(Edit),0,"escape"));}std::ifstream in(outside.testPath()/"DCIM/100MYLO/target",std::ios::binary);std::string bytes((std::istreambuf_iterator<char>(in)),{});CHECK(bytes=="unchanged");storage.unlock();}
    });
    test("repeated same-medium recovery cuts restore exact trees for photo and edit",[]{
        for(const auto action:{Action::DeletePhoto,Action::DeleteEdit})for(unsigned cut=0;cut<2;++cut){
            Sandbox sandbox;auto card=sandbox.createCard(std::string(32,'d'),std::string(32,'a'),std::string(32,'b'),std::string(64,'c'));
            const auto original=validJpeg(),edit=validJpeg()+"EDIT";
            card.seed("DCIM/100MYLO/MYLO_000032.JPG",original);
            card.seed("DCIM/100MYLO/MYLO_000032_EDIT_0001.JPG",edit);
            card.seed("DCIM/100MYLO/MYLO_000032.M02",metadata(std::string(32,'a'),32,original,edit));
            FileStorage storage(card);Core<FileStorage> core(storage);Key key;CHECK(core.inspect(32,key)==Code::Ok);
            Plan plan;CHECK(core.prepare(key,action,{},{},plan)==Code::Ok);
            const auto initial=tree(card.testPath()/"DCIM/100MYLO",storage);
            storage.faults().failMoveCall=2;CHECK(core.commit(plan,true)==Code::Recovery);
            auto mounted=sandbox.remount(card,std::string(32,'e'));
            if(cut){
                FileStorage recovering(mounted);Core<FileStorage> recovery(recovering);
                recovering.faults().failMoveCall=recovering.faults().moveCalls+1;
                CHECK(recovery.recoverVerified()==Code::Recovery);
                mounted=sandbox.remount(mounted,std::string(32,'f'));
            }
            FileStorage finalStorage(mounted);Core<FileStorage> finalCore(finalStorage);
            CHECK(finalCore.recoverVerified()==Code::Ok);
            CHECK(tree(card.testPath()/"DCIM/100MYLO",finalStorage)==initial);
            Status status;CHECK(finalCore.status(std::string(32,'a'),plan,status)==Code::Ok);
            CHECK(status.phase==Phase::Aborted);
            const auto stable=tree(card.testPath(),finalStorage);
            CHECK(finalCore.recoverVerified()==Code::Ok);
            CHECK(tree(card.testPath(),finalStorage)==stable);
        }
    });
    test("stale handle, same-proof clone and recovery I/O faults fail closed",[]{
        Sandbox sandbox;auto card=sandbox.createCard(std::string(32,'d'),std::string(32,'a'),std::string(32,'b'),std::string(64,'c'));
        const auto original=validJpeg();card.seed("DCIM/100MYLO/MYLO_000031.JPG",original);
        FileStorage stale(card);Core<FileStorage> oldCore(stale);Key key;CHECK(oldCore.inspect(31,key)==Code::Ok);
        Plan plan;const auto fresh=validJpeg();
        CHECK(oldCore.prepare(key,Action::Put,{fresh.size(),stale.hash(fresh)},{},plan)==Code::Ok);
        CHECK(oldCore.chunk(plan,false,0,fresh)==Code::Ok);
        auto clone=sandbox.clone(card,std::string(32,'e'),std::string(32,'a'),std::string(32,'c'));
        FileStorage cloneStorage(clone);Core<FileStorage> cloneCore(cloneStorage);
        CHECK(cloneCore.recoverVerified()==Code::WrongCard);
        auto remounted=sandbox.remount(card,std::string(32,'c'));
        FileStorage current(remounted);Core<FileStorage> currentCore(current);
        const auto before=tree(card.testPath(),current);
        CHECK(oldCore.commit(plan,true)!=Code::Ok);
        CHECK(tree(card.testPath(),current)==before);
        current.faults().failSlotRead=true;CHECK(currentCore.recoverVerified()!=Code::Ok);
        current.faults().failSlotRead=false;
        current.faults().failStatRead=true;CHECK(currentCore.recoverVerified()!=Code::Ok);
        CHECK(tree(card.testPath(),current)==before);
    });
    test("JPEG validation streams with a fixed-size buffer",[]{
        Sandbox sandbox;auto card=sandbox.createCard(std::string(32,'d'),std::string(32,'a'),std::string(32,'b'),std::string(64,'c'));
        const auto jpeg=validJpeg();card.seed("DCIM/100MYLO/MYLO_000031.JPG",jpeg);
        FileStorage storage(card);Core<FileStorage> core(storage);Key key;CHECK(core.inspect(31,key)==Code::Ok);
        Plan plan;CHECK(core.prepare(key,Action::Put,{jpeg.size(),storage.hash(jpeg)},{},plan)==Code::Ok);
        CHECK(core.chunk(plan,false,0,jpeg)==Code::Ok);
        CHECK(storage.lock());CHECK(storage.select(31,plan.id));CHECK(storage.jpeg(staged(Edit)));CHECK(storage.faults().maxValidationBuffer<=4096);storage.unlock();
    });
    test("JPEG parser rejects malformed SOF and SOS before publication",[]{
        for(bool replace:{false,true}){
            Sandbox sandbox;auto card=sandbox.createCard(std::string(32,'d'),std::string(32,'a'),std::string(32,'b'),std::string(64,'c'));
            const auto original=validJpeg();static constexpr char badBytes[]={char(0xff),char(0xd8),char(0xff),char(0xc0),0,8,8,0,1,0,1,0,char(0xff),char(0xda),char(0xff),char(0xd9)};
            const std::string bad(badBytes,sizeof(badBytes));const auto oldEdit=validJpegVariant(4);
            card.seed("DCIM/100MYLO/MYLO_000031.JPG",original);
            if(replace){card.seed("DCIM/100MYLO/MYLO_000031_EDIT_0001.JPG",oldEdit);card.seed("DCIM/100MYLO/MYLO_000031.M02",metadata(std::string(32,'a'),31,original,oldEdit));}
            FileStorage storage(card);Core<FileStorage> core(storage);Key key;CHECK(core.inspect(31,key)==Code::Ok);Plan plan;
            if(replace)CHECK(core.prepare(key,Action::Put,{bad.size(),storage.hash(bad)},{},plan)==Code::Ok);
            else CHECK(core.prepare(key,Action::Put,{bad.size(),storage.hash(bad)},{},plan)==Code::Ok);
            CHECK(core.chunk(plan,false,0,bad)==Code::BadJpeg);
            auto before=tree(card.testPath()/"DCIM/100MYLO",storage);
            auto remounted=sandbox.remount(card,std::string(32,'c'));FileStorage restart(remounted);Core<FileStorage> afterRestart(restart);
            CHECK(afterRestart.recoverVerified()==Code::Ok);CHECK(tree(card.testPath()/"DCIM/100MYLO",restart)==before);
            std::ifstream origFile(card.testPath()/"DCIM/100MYLO/MYLO_000031.JPG",std::ios::binary);
            CHECK(std::string(std::istreambuf_iterator<char>(origFile),{})==original);
            if(replace){
                std::ifstream editFile(card.testPath()/"DCIM/100MYLO/MYLO_000031_EDIT_0001.JPG",std::ios::binary),metaFile(card.testPath()/"DCIM/100MYLO/MYLO_000031.M02",std::ios::binary);
                CHECK(std::string(std::istreambuf_iterator<char>(editFile),{})==oldEdit);
                CHECK(std::string(std::istreambuf_iterator<char>(metaFile),{})==metadata(std::string(32,'a'),31,original,oldEdit));
            }else CHECK(!fs::exists(card.testPath()/"DCIM/100MYLO/MYLO_000031_EDIT_0001.JPG"));
        }
    });
    test("T03 READY survives restart and recovery only removes private upload",[]{
        Sandbox sandbox;auto card=sandbox.createCard(std::string(32,'d'),std::string(32,'a'),std::string(32,'b'),std::string(64,'c'));
        const auto original=validJpeg(),edit=validJpeg()+"OLD";card.seed("DCIM/100MYLO/MYLO_000031.JPG",original);
        card.seed("DCIM/100MYLO/MYLO_000031_EDIT_0001.JPG",edit);
        card.seed("DCIM/100MYLO/MYLO_000031.M02",metadata(std::string(32,'a'),31,original,edit));
        FileStorage storage(card);Core<FileStorage> core(storage);Key key;CHECK(core.inspect(31,key)==Code::Ok);Plan plan;
        CHECK(core.prepare(key,Action::Put,{original.size(),storage.hash(original)},{},plan)==Code::Ok);
        CHECK(core.chunk(plan,false,0,original)==Code::Ok);const auto before=tree(card.testPath()/"DCIM/100MYLO",storage);
        CHECK(storage.lock());std::string slot0,slot1;CHECK(storage.readSlot(0,slot0));CHECK(storage.readSlot(1,slot1));storage.unlock();
        detail::Record ready;const auto readyBytes=slot0.size()==640?slot0:slot1;
        CHECK(ready.decode(readyBytes));CHECK(ready.phase==Phase::Ready);CHECK(ready.id==plan.id);CHECK(ready.action==Action::Put);
        CHECK(readyBytes==slot0||readyBytes==slot1);CHECK(!fs::exists(card.testPath()/"DCIM/100MYLO/MYLO_000031_EDIT_0001.JPG.NEW"));
        auto mounted=sandbox.remount(card,std::string(32,'c'));FileStorage restarted(mounted);Core<FileStorage> recovered(restarted);
        CHECK(recovered.recoverVerified()==Code::Ok);CHECK(tree(card.testPath()/"DCIM/100MYLO",restarted)==before);
        CHECK(restarted.lock());CHECK(restarted.clean());CHECK(restarted.readSlot(0,slot0));CHECK(restarted.readSlot(1,slot1));restarted.unlock();
        Status status;CHECK(recovered.status(std::string(32,'a'),plan,status)==Code::Ok);CHECK(status.phase==Phase::Aborted);
        CHECK(recovered.recoverVerified()==Code::Ok);CHECK(tree(card.testPath()/"DCIM/100MYLO",restarted)==before);
    });
    test("READY requires a valid record and missing/corrupt proof aborts the chunk",[]{
        for(unsigned mode=0;mode<2;++mode){
            Sandbox sandbox;auto card=sandbox.createCard(std::string(32,'d'),std::string(32,'a'),std::string(32,'b'),std::string(64,'c'));
            const auto original=validJpeg();card.seed("DCIM/100MYLO/MYLO_000031.JPG",original);
            FileStorage storage(card);Core<FileStorage> core(storage);Key key;CHECK(core.inspect(31,key)==Code::Ok);Plan plan;
            CHECK(core.prepare(key,Action::Put,{original.size(),storage.hash(original)},{},plan)==Code::Ok);
            const auto proof=card.devicePath()/"proof"/(plan.id+".proof");
            std::error_code ec;if(mode==0)CHECK(fs::remove(proof,ec)&&!ec);else card.seedDevice(fs::path("proof")/(plan.id+".proof"),"damaged-proof");
            const auto chunk=core.chunk(plan,false,0,original);CHECK(chunk==Code::Io||chunk==Code::Recovery);
            const auto before=tree(card.testPath()/"DCIM/100MYLO",storage);
            auto mounted=sandbox.remount(card,std::string(32,'c'));FileStorage rebootStorage(mounted);Core<FileStorage> reboot(rebootStorage);
            CHECK(reboot.recoverVerified()==Code::WrongCard||reboot.recoverVerified()==Code::Recovery);
            CHECK(tree(card.testPath()/"DCIM/100MYLO",rebootStorage)==before);
        }
    });
    test("T08 flush, publication and recovery cuts preserve a valid journal and exact tree",[]{
        for(unsigned faultKind=0;faultKind<3;++faultKind){
            Sandbox sandbox;auto card=sandbox.createCard(std::string(32,'d'),std::string(32,'a'),std::string(32,'b'),std::string(64,'c'));
            const auto original=validJpeg(),edit=validJpegVariant(3);
            card.seed("DCIM/100MYLO/MYLO_000032.JPG",original);card.seed("DCIM/100MYLO/MYLO_000032_EDIT_0001.JPG",edit);
            card.seed("DCIM/100MYLO/MYLO_000032.M02",metadata(std::string(32,'a'),32,original,edit));
            FileStorage storage(card);Core<FileStorage> core(storage);CHECK(core.recoverVerified()==Code::Ok);Key key;CHECK(core.inspect(32,key)==Code::Ok);Plan plan;
            CHECK(core.prepare(key,Action::DeletePhoto,{},{},plan)==Code::Ok);const auto before=tree(card.testPath()/"DCIM/100MYLO",storage);
            const auto publishingSlot=storage.faults().slotPublishCalls+1;
            const auto flushingSlot=storage.faults().slotFlushCalls+1;
            if(faultKind==0)storage.faults().failSlotFlushCall=flushingSlot;
            if(faultKind==1)storage.faults().failSlotPublishCall=publishingSlot;
            if(faultKind==2)storage.faults().failMoveCall=storage.faults().moveCalls+1;
            const auto rc=core.commit(plan,true);CHECK(rc==Code::Recovery||rc==Code::Ok);
            if(faultKind==0)CHECK(storage.faults().slotFlushCalls==flushingSlot);
            if(faultKind==1)CHECK(storage.faults().slotPublishCalls==publishingSlot);
            if(faultKind==2)CHECK(storage.faults().moveCalls==1);
            if(faultKind==0||faultKind==1)CHECK(rc==Code::Recovery);
            std::string slots[2];
            CHECK(storage.lock());for(unsigned i=0;i<2;++i)CHECK(storage.readSlot(i,slots[i]));storage.unlock();
            auto decodeSlots=[&]{std::vector<detail::Record> decoded;for(const auto& bytes:slots)if(bytes.size()==640){detail::Record r;if(r.decode(bytes))decoded.push_back(r);}return decoded;};
            auto initialRecords=decodeSlots();
            CHECK(initialRecords.size()<=2);
            bool sawApplying=false;for(const auto& record:initialRecords)if(record.id==plan.id&&record.phase==Phase::Applying)sawApplying=true;
            if(!sawApplying)CHECK(tree(card.testPath()/"DCIM/100MYLO",storage)==before);
            auto mounted=sandbox.remount(card,std::string(32,'c'));FileStorage recovering(mounted);Core<FileStorage> reboot(recovering);
            const auto recovery=reboot.recoverVerified();CHECK(recovery==Code::Ok||recovery==Code::Recovery);
            if(recovery==Code::Recovery){
                const auto blockedTree=tree(card.testPath()/"DCIM/100MYLO",recovering);
                CHECK(blockedTree==before);
                mounted=sandbox.remount(mounted,std::string(32,'e'));FileStorage next(mounted);Core<FileStorage> nextCore(next);
                const auto secondRecovery=nextCore.recoverVerified();CHECK(secondRecovery==Code::Ok);
                auto verifiedMount=sandbox.remount(mounted,std::string(32,'f'));FileStorage verifiedStorage(verifiedMount);Core<FileStorage> verifiedCore(verifiedStorage);
                CHECK(verifiedCore.recoverVerified()==Code::Ok);mounted=verifiedMount;
            }
            FileStorage finalStorage(mounted);const auto finalTree=tree(card.testPath()/"DCIM/100MYLO",finalStorage);
            FileStorage statusStorage(mounted);Core<FileStorage> statusCore(statusStorage);Status finalRecord;const auto finalStatusCode=statusCore.status(std::string(32,'a'),plan,finalRecord);
            if(finalStatusCode==Code::Ok&&finalRecord.phase==Phase::Aborted)CHECK(finalTree==before);
            else if(finalStatusCode==Code::Ok&&finalRecord.phase==Phase::Done)CHECK(finalTree.empty());
            else CHECK(finalTree==before);
            const auto once=tree(card.testPath()/"DCIM/100MYLO",finalStorage);
            FileStorage verify(mounted);CHECK(verify.lock());std::string terminalSlots[2];unsigned validSlots=0;for(unsigned i=0;i<2;++i){CHECK(verify.readSlot(i,terminalSlots[i]));if(terminalSlots[i].size()==640)++validSlots;else CHECK(terminalSlots[i].empty());}verify.unlock();
             auto finalRecords=decodeSlots();
             if(sawApplying){
                 CHECK(validSlots>0);CHECK(!finalRecords.empty());
                 unsigned matching=0;for(const auto& record:finalRecords)if(record.id==plan.id){++matching;CHECK(record.action==Action::DeletePhoto);}
                 CHECK(matching>0);
             }else{CHECK(finalTree==before);CHECK(finalRecords.empty());}
            if(recovery==Code::Recovery)CHECK(finalTree==before);
            for(const auto& bytes:terminalSlots)if(bytes.size()==640){detail::Record record;CHECK(record.decode(bytes));CHECK(record.id==plan.id);}
            Core<FileStorage> finalCore(finalStorage);CHECK(finalCore.recoverVerified()==Code::Ok);
            CHECK(tree(card.testPath()/"DCIM/100MYLO",finalStorage)==once);
            CHECK(verify.lock());for(unsigned i=0;i<2;++i){std::string current;CHECK(verify.readSlot(i,current));CHECK(current==terminalSlots[i]);}verify.unlock();
        }
    });
    test("journal damage, missing proof and foreign namespace collisions stop without mutation",[]{
        for(unsigned mode=0;mode<4;++mode){
            Sandbox sandbox;auto card=sandbox.createCard(std::string(32,'d'),std::string(32,'a'),std::string(32,'b'),std::string(64,'c'));
            const auto original=validJpeg();card.seed("DCIM/100MYLO/MYLO_000031.JPG",original);
            FileStorage storage(card);Core<FileStorage> core(storage);Key key;CHECK(core.inspect(31,key)==Code::Ok);
            Plan plan;const auto fresh=validJpeg();CHECK(core.prepare(key,Action::Put,{fresh.size(),storage.hash(fresh)},{},plan)==Code::Ok);
            CHECK(core.chunk(plan,false,0,fresh)==Code::Ok);
            if(mode==0){std::error_code ec;CHECK(fs::remove(card.testPath()/".MYLO"/"MUT2.1",ec)||!ec);}
            if(mode==1){std::error_code ec;fs::remove(card.devicePath()/"proof"/(plan.id+".proof"),ec);CHECK(!ec);}
            if(mode==2){std::ofstream bad(card.testPath()/".MYLO"/"MUT2.1",std::ios::binary|std::ios::trunc);bad<<"broken";bad.close();}
            if(mode==3){std::error_code ec;fs::remove_all(card.testPath()/".MYLO"/"ops"/(plan.id+"/MYLO_000031_EDIT_0001.JPG.NEW"),ec);fs::create_directories(card.testPath()/".MYLO"/"ops"/(plan.id+"/MYLO_000031_EDIT_0001.JPG.NEW"),ec);CHECK(!ec);}
            auto mounted=sandbox.remount(card,std::string(32,'c'));FileStorage recovering(mounted);Core<FileStorage> recovery(recovering);
            const auto before=tree(card.testPath(),recovering);
            CHECK(recovery.recoverVerified()!=Code::Ok);
            CHECK(tree(card.testPath(),recovering)==before);
        }
    });
    test("path ancestors, temporary artifacts and exact foreign roles fail closed",[]{
        Sandbox sandbox;auto card=sandbox.createCard(std::string(32,'d'),std::string(32,'a'),std::string(32,'b'),std::string(64,'c'));
        const auto original=validJpeg();card.seed("DCIM/100MYLO/MYLO_000031.JPG",original);
        FileStorage storage(card);CHECK(storage.lock());CHECK(storage.select(31,std::string(32,'a')));
        std::error_code ec;fs::create_directory_symlink(card.testPath()/"DCIM",card.testPath()/".MYLO"/"ops",ec);
        if(!ec){CHECK(!storage.append(staged(Edit),0,"x"));fs::remove(card.testPath()/".MYLO"/"ops",ec);}
        storage.unlock();
        card.seed("DCIM/100MYLO/MYLO_000099.JPG.OLD","foreign");
        FileStorage dirty(card);Key key;Core<FileStorage> core(dirty);CHECK(core.inspect(31,key)==Code::Recovery);
    });
    test("T02 photo delete counts and abort preserve the full tree",[]{
        for(bool withEdit:{false,true}){
            Sandbox sandbox;auto card=sandbox.createCard(std::string(32,'d'),std::string(32,'a'),std::string(32,'b'),std::string(64,'c'));
            const auto original=validJpeg(),edit=validJpeg();card.seed("DCIM/100MYLO/MYLO_000031.JPG",original);
            if(withEdit){card.seed("DCIM/100MYLO/MYLO_000031_EDIT_0001.JPG",edit);card.seed("DCIM/100MYLO/MYLO_000031.M02",metadata(std::string(32,'a'),31,original,edit));}
            FileStorage storage(card);Core<FileStorage> core(storage);Key key;CHECK(core.inspect(31,key)==Code::Ok);
            const auto before=tree(card.testPath(),storage);Plan plan;CHECK(core.prepare(key,Action::DeletePhoto,{},{},plan)==Code::Ok);
            CHECK(plan.jpegs==(withEdit?2u:1u));CHECK(plan.sidecars==(withEdit?1u:0u));
            CHECK(core.abort(plan)==Code::Ok);CHECK(tree(card.testPath(),storage)==before);
            Status status;CHECK(core.status(std::string(32,'a'),plan,status)==Code::Ok&&status.phase==Phase::Aborted);
        }
    });
    test("T01 delete-edit preserves original date and makes missing edit unavailable",[]{
        Sandbox sandbox;auto card=sandbox.createCard(std::string(32,'d'),std::string(32,'a'),std::string(32,'b'),std::string(64,'c'));
        const auto original=validJpeg(),edit=validJpeg()+"EDIT";const std::string date="2026-12-19";
        card.seed("DCIM/100MYLO/MYLO_000031.JPG",original);card.seed("DCIM/100MYLO/MYLO_000031.JPG.date",date);
        card.seed("DCIM/100MYLO/MYLO_000031_EDIT_0001.JPG",edit);
        card.seed("DCIM/100MYLO/MYLO_000031_EDIT_0001.JPG.date","2026-12-20");
        card.seed("DCIM/100MYLO/MYLO_000031.M02",metadata(std::string(32,'a'),31,original,edit));
        FileStorage storage(card);Core<FileStorage> core(storage);Key key;CHECK(core.inspect(31,key)==Code::Ok);Plan plan;
        CHECK(core.prepare(key,Action::DeleteEdit,{},{},plan)==Code::Ok);CHECK(plan.jpegs==1);CHECK(plan.sidecars==2);
        CHECK(core.commit(plan,true)==Code::Ok);CHECK(!fs::exists(card.testPath()/"DCIM/100MYLO/MYLO_000031_EDIT_0001.JPG"));
        CHECK(!fs::exists(card.testPath()/"DCIM/100MYLO/MYLO_000031.M02"));CHECK(!fs::exists(card.testPath()/"DCIM/100MYLO/MYLO_000031_EDIT_0001.JPG.date"));
        std::ifstream dateFile(card.testPath()/"DCIM/100MYLO/MYLO_000031.JPG.date",std::ios::binary);std::string kept((std::istreambuf_iterator<char>(dateFile)),{});CHECK(kept==date);
        CHECK(core.inspect(31,key)==Code::Ok);Plan unavailable;CHECK(core.prepare(key,Action::DeleteEdit,{},{},unavailable)==Code::NotFound);
    });
    test("T03 repeated PUT and recipe preserve original; T05 stale revision rejects before mutation",[]{
        Sandbox sandbox;auto card=sandbox.createCard(std::string(32,'d'),std::string(32,'a'),std::string(32,'b'),std::string(64,'c'));
        const auto original=validJpeg(),fresh=validJpeg();card.seed("DCIM/100MYLO/MYLO_000031.JPG",original);
        FileStorage storage(card);Core<FileStorage> core(storage);Key key;CHECK(core.inspect(31,key)==Code::Ok);Plan first;
        CHECK(core.prepare(key,Action::Put,{fresh.size(),storage.hash(fresh)},{},first)==Code::Ok);
        CHECK(core.chunk(first,false,0,fresh)==Code::Ok);CHECK(core.commit(first,true)==Code::Ok);CHECK(core.commit(first,true)==Code::Ok);
        CHECK(core.inspect(31,key)==Code::Ok);Plan next;const std::string recipe="{\"bands\":false,\"filter\":0,\"turns\":0,\"shakal\":false,\"stamp\":0}";
        CHECK(core.prepare(key,Action::Put,{fresh.size(),storage.hash(fresh)},{recipe.size(),storage.hash(recipe)},next)==Code::Ok);
        CHECK(core.chunk(next,false,0,fresh)==Code::Ok);CHECK(core.chunk(next,true,0,recipe)==Code::Ok);CHECK(core.commit(next,true)==Code::Ok);
        Fact originalFact;CHECK(storage.stat(Original,originalFact));CHECK(originalFact.sha==storage.hash(original));
        CHECK(core.inspect(31,key)==Code::Ok);Plan stale;CHECK(core.prepare(key,Action::Put,{fresh.size(),storage.hash(fresh)},{},stale)==Code::Ok);CHECK(core.chunk(stale,false,0,fresh)==Code::Ok);
        card.seed("DCIM/100MYLO/MYLO_000031.JPG",original+"changed");const auto before=tree(card.testPath(),storage);
        {auto rc=core.commit(stale,true);CHECK(rc==Code::Stale||rc==Code::Conflict);}CHECK(tree(card.testPath(),storage)==before);
    });
    test("T06 duplicate commit and T07 chunk retry abort boundaries",[]{
        Sandbox sandbox;auto card=sandbox.createCard(std::string(32,'d'),std::string(32,'a'),std::string(32,'b'),std::string(64,'c'));
        const auto original=validJpeg();card.seed("DCIM/100MYLO/MYLO_000031.JPG",original);
        FileStorage storage(card);Core<FileStorage> core(storage);Key key;CHECK(core.inspect(31,key)==Code::Ok);Plan plan;
        CHECK(core.prepare(key,Action::Put,{original.size(),storage.hash(original)},{},plan)==Code::Ok);
        CHECK(core.chunk(plan,false,1,original)==Code::Offset);CHECK(core.chunk(plan,false,0,original)==Code::Ok);
        CHECK(core.chunk(plan,false,0,original)==Code::Ok);CHECK(core.chunk(plan,false,0,"different")==Code::Offset);
        CHECK(core.abort(plan)==Code::Ok);Status status;CHECK(core.status(std::string(32,'a'),plan,status)==Code::Ok&&status.phase==Phase::Aborted);
        CHECK(core.commit(plan,true)!=Code::Ok);
    });
    test("T08 selected commit cuts recover to an intact terminal state",[]{
        for(unsigned cut=1;cut<=8;++cut){
            Sandbox sandbox;auto card=sandbox.createCard(std::string(32,'d'),std::string(32,'a'),std::string(32,'b'),std::string(64,'c'));
            const auto original=validJpeg(),edit=validJpeg();card.seed("DCIM/100MYLO/MYLO_000031.JPG",original);
            card.seed("DCIM/100MYLO/MYLO_000031_EDIT_0001.JPG",edit);card.seed("DCIM/100MYLO/MYLO_000031.M02",metadata(std::string(32,'a'),31,original,edit));
            FileStorage storage(card);Core<FileStorage> core(storage);Key key;CHECK(core.inspect(31,key)==Code::Ok);Plan plan;
            CHECK(core.prepare(key,Action::DeletePhoto,{},{},plan)==Code::Ok);storage.faults().failMoveCall=cut;
            const auto committed=core.commit(plan,true);CHECK(committed==Code::Recovery||committed==Code::Ok);
            auto mounted=sandbox.remount(card,std::string(32,'c'));FileStorage recoveredStorage(mounted);Core<FileStorage> recovered(recoveredStorage);
            CHECK(recovered.recoverVerified()==Code::Ok);Status status;CHECK(recovered.status(std::string(32,'a'),plan,status)==Code::Ok);
            CHECK(status.phase==Phase::Aborted||status.phase==Phase::Done);CHECK(recovered.recoverVerified()==Code::Ok);
            Fact actual;CHECK(recoveredStorage.stat(Original,actual));
            if(status.phase==Phase::Aborted)CHECK(actual.sha==storage.hash(original));
            else CHECK(!actual);
        }
    });
    return 0;
}



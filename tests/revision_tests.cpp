#include "../src/album_files.hpp"
#include "test.hpp"
#include <chrono>
#include <iostream>
using namespace mylo::revision;
struct PowerLoss {};
struct Disk : AlbumFiles {
    unsigned mutations=0,cut=0;
    bool full=false,corrupt=false;
    Disk():AlbumFiles{fs::temp_directory_path()/("m02-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()))}{
        fs::create_directories(file(directory));
    }
    ~Disk(){std::error_code ec;fs::remove_all(root,ec);}
    bool finish(bool ok){
        if(ok&&++mutations==cut)throw PowerLoss{};
        return ok;
    }
    bool put(const string& p,const uint8_t* bytes,size_t n){
        if(full||corrupt){AlbumFiles::put(p,bytes,n-1);return corrupt;}
        return finish(AlbumFiles::put(p,bytes,n));
    }
    bool move(const string& a,const string& b){return finish(AlbumFiles::move(a,b));}
    bool drop(const string& p){return !has(p)||finish(AlbumFiles::drop(p));}
};
using Tx=Transaction<Disk>;
static string seed(Disk& d,Tx& t){
    std::ofstream(d.file(t.base+".JPG"))<<"abc";
    auto sha=d.hash(t.base+".JPG");
    CHECK(sha=="ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    return sha;
}
static Result save(Tx& tx,const string& sha,char version){
    const uint8_t data[]={255,216,uint8_t(version),255,217};
    return tx.save(data,sizeof(data),string(1,version),sha);
}
int main(){
    test("revision_reboot_after_every_mutation",[]{
        for(bool prior:{false,true})for(unsigned point=1;point<32;++point){
            Disk disk;Tx tx(disk,42);auto sha=seed(disk,tx);
            if(prior)CHECK(save(tx,sha,'1')==Result::Saved);
            disk.mutations=0;disk.cut=point;
            try{CHECK(save(tx,sha,'2')==Result::Saved);break;}catch(PowerLoss&){}
            disk.cut=0;
            Tx reboot(disk,42);CHECK(reboot.recover());CHECK(reboot.recover());
            CHECK(disk.hash(tx.base+".JPG")==sha);
            if(!disk.has(tx.jpg)){CHECK(!prior&&!disk.has(tx.meta));continue;}
            auto jpeg=disk.text(tx.jpg),meta=disk.text(tx.meta);
            CHECK(jpeg.size()==5);
            CHECK(jpeg[2]=='2'||(prior&&jpeg[2]=='1'));
            CHECK(meta.find(disk.hash(tx.jpg))!=string::npos);
            CHECK(meta.find(string("\"recipe\":")+jpeg[2]+"}")!=string::npos);
        }
    });
    test("revision_interrupt_rollback_and_damage_marker",[]{
        for(unsigned point=1;point<=8;++point){
            Disk d;Tx tx(d,42);auto sha=seed(d,tx);
            CHECK(save(tx,sha,'1')==Result::Saved);
            auto jpeg=d.text(tx.jpg),side=d.text(tx.meta);
            d.mutations=0;d.cut=8;
            try{save(tx,sha,'2');}catch(PowerLoss&){}
            CHECK(d.has(tx.txn));
            auto journal=d.text(tx.txn);
            std::ofstream(d.file(tx.txn))<<"M02:0";
            CHECK(!tx.recover());
            std::ofstream(d.file(tx.txn))<<journal;
            d.mutations=0;d.cut=point;
            try{tx.recover();}catch(PowerLoss&){}
            d.cut=0;CHECK(tx.recover());
            CHECK(d.text(tx.jpg)==jpeg&&d.text(tx.meta)==side);
        }
    });
    test("revision_full_corrupt_conflict_and_card_swap",[]{
        Disk d;Tx t(d,42);auto sha=seed(d,t);
        CHECK(save(t,sha,'1')==Result::Saved);
        auto first=d.text(t.jpg),meta=d.text(t.meta);
        d.full=true;CHECK(save(t,sha,'2')==Result::Failed);d.full=false;
        d.corrupt=true;CHECK(save(t,sha,'2')==Result::Failed);d.corrupt=false;
        std::ofstream(d.file(identity))<<string(32,'a');
        CHECK(save(t,sha,'2')==Result::Conflict);
        CHECK(d.text(t.jpg)==first&&d.text(t.meta)==meta);
        CHECK(save(t,string(64,'0'),'2')==Result::Failed);
        CHECK(d.hash(t.base+".JPG")==sha);
    });
}

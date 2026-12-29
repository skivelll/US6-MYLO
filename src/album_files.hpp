#pragma once
#include "mylo/photo_revision.hpp"
#include <filesystem>
#include <fstream>
#include <random>
#include <cstring>

namespace mylo::revision {
// Host simulator, bounded by the JPEG reader's 16 MiB limit. Firmware uses
// incremental mbedTLS instead. SHA-256, FIPS 180-4, sections 4.2.2 and 6.2.
inline string digest_bytes(const uint8_t* bytes,size_t n){
    constexpr uint32_t k[]={
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
    uint32_t h[]={0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    auto r=[](uint32_t x,int i){return (x>>i)|(x<<(32-i));};
    const size_t total=(n+72)/64*64;
    for(size_t pos=0;pos<total;pos+=64){
        uint32_t w[64]{};
        for(size_t j=0;j<64;++j){
            auto i=pos+j;
            uint32_t v=i<n?bytes[i]:i==n?128:i<total-8?0:uint8_t((uint64_t(n)*8)>>((total-1-i)*8));
            w[j/4]=w[j/4]*256+v;
        }
        auto a=h[0],b=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],z=h[7];
        for(int i=0;i<64;++i){
            if(i>=16){
                auto x=w[i-15],y=w[i-2];
                w[i]=w[i-16]+(r(x,7)^r(x,18)^(x>>3))+w[i-7]+(r(y,17)^r(y,19)^(y>>10));
            }
            auto t=z+(r(e,6)^r(e,11)^r(e,25))+((e&f)^(~e&g))+k[i]+w[i];
            auto u=(r(a,2)^r(a,13)^r(a,22))+((a&b)^(a&c)^(b&c));
            z=g;g=f;f=e;e=d+t;d=c;c=b;b=a;a=t+u;
        }
        h[0]+=a;h[1]+=b;h[2]+=c;h[3]+=d;h[4]+=e;h[5]+=f;h[6]+=g;h[7]+=z;
    }
    string result;
    for(auto word:h)for(int i=24;i>=0;i-=8){uint8_t v=word>>i;result+=hex(&v,1);}
    return result;
}
namespace fs=std::filesystem;
struct AlbumFiles {
    fs::path root;
    fs::path file(const string& p)const{return root/p.substr(1);}
    bool has(const string& p)const{return fs::exists(fs::symlink_status(file(p)));}
    bool drop(const string& p)const{
        return !has(p)||(fs::is_regular_file(fs::symlink_status(file(p)))&&fs::remove(file(p)));
    }
    bool move(const string& a,const string& b)const{
        if(has(b)||!fs::is_regular_file(fs::symlink_status(file(a))))return false;
        fs::rename(file(a),file(b));return true;
    }
    bool put(const string& p,const uint8_t* data,size_t n)const{
        if(has(p))return false;
        std::ofstream out(file(p),std::ios::binary);
        out.write(reinterpret_cast<const char*>(data),n);out.close();return bool(out);
    }
    string text(const string& p,size_t limit=1024)const{
        if(!fs::is_regular_file(fs::symlink_status(file(p)))||fs::file_size(file(p))>limit)return {};
        string data(fs::file_size(file(p)),0);
        std::ifstream in(file(p),std::ios::binary);
        return in.read(data.data(),data.size())?data:string{};
    }
    string key()const{
        std::random_device random;uint8_t bytes[16];
        for(auto& v:bytes)v=uint8_t(random());
        return hex(bytes,16);
    }
    string digest(const uint8_t* data,size_t n)const{return digest_bytes(data,n);}
    string hash(const string& p)const{
        auto data=text(p,16*1024*1024);
        return data.empty()?string{}:digest(reinterpret_cast<const uint8_t*>(data.data()),data.size());
    }
    bool conflict(unsigned id)const{
        char prefix[32];snprintf(prefix,sizeof(prefix),"MYLO_%06u_EDIT_",id);
        unsigned found=0;
        for(auto& entry:fs::directory_iterator(file(directory))){
            auto name=entry.path().filename().string();
            for(char& c:name)if(c>='a'&&c<='z')c-=32;
            if(name.find(prefix)==0&&name.size()>=4&&name.substr(name.size()-4)==".JPG"){
                unsigned edit=0;
                const auto digits=name.substr(std::strlen(prefix),4);
                bool numeric=digits.size()==4;
                for(char c:digits)if(c<'0'||c>'9')numeric=false;
                if(numeric)for(char c:digits)edit=edit*10+unsigned(c-'0');
                if(++found>1||!numeric||!edit||name!=string(prefix)+"0001.JPG"||!has(string(directory)+name)||
                   !fs::is_regular_file(entry.symlink_status()))return true;
            }
        }
        return false;
    }
};
}

#pragma once
#include <cstddef>
#include <cstdint>
#include <string_view>

// Dedicated strict input for the MYLO deletion POST routes. The Arduino
// WebServer parser usually allocates based on client.available(), which can
// exceed Content-Length. Never do so for mutation messages. All timeouts
// below share one absolute budget (not one deadline per received byte).
namespace mylo::http_delete_input {
constexpr size_t maxBody=1024,maxFastBody=4352,maxHeaderLine=512,maxHeaders=4096;
// Only the explicitly negotiated chunk endpoint may receive a larger body.
inline size_t bodyLimit(std::string_view path){return path=="/api/v1/photos/put_chunk2"?maxFastBody:maxBody;}
constexpr uint32_t timeoutMs=4000;
inline bool length(std::string_view text,size_t& n,size_t limit=maxBody){
    n=0;if(text.empty()||text.size()>4||(text.size()>1&&text.front()=='0'))return false;
    size_t v=0;
    for(char c:text){if(c<'0'||c>'9')return false;v=v*10+unsigned(c-'0');}
    if((limit!=maxBody&&limit!=maxFastBody)||v<2||v>limit)return false;n=v;return true;
}
inline bool headerName(std::string_view text){
    if(text.empty())return false;
    for(char c:text){
        const bool alpha=(c>='a'&&c<='z')||(c>='A'&&c<='Z'),digit=c>='0'&&c<='9';
        if(!alpha&&!digit&&std::string_view("!#$%&'*+-.^_`|~").find(c)==std::string_view::npos)return false;
    }
    return true;
}
class HeaderFence {
    unsigned seen=0;
    static bool equal(std::string_view a,std::string_view b){
        if(a.size()!=b.size())return false;
        for(size_t i=0;i<a.size();++i){
            char c=a[i];if(c>='A'&&c<='Z')c=char(c+32);
            if(c!=b[i])return false;
        }
        return true;
    }
public:
    bool accept(std::string_view name){
        if(!headerName(name))return false;
        constexpr std::string_view critical[]={"host","origin","sec-fetch-site","x-mylo-session","content-type","content-length"};
        for(unsigned i=0;i<sizeof(critical)/sizeof(critical[0]);++i)if(equal(name,critical[i])){
            const unsigned bit=1u<<i;if(seen&bit)return false;seen|=bit;break;
        }
        return true;
    }
};

template<class Client,class Clock,class Pause>
int byte(Client& client,uint32_t start,Clock now,Pause wait){
    while(uint32_t(now()-start)<timeoutMs){
        if(client.available()>0){const int c=client.read();if(c>=0&&c<=255)return c;}
        wait();
    }
    return -1;
}
template<class Client,class Clock,class Pause>
bool line(Client& client,char* out,size_t& size,uint32_t start,Clock now,Pause wait){
    size=0;
    if(!out)return false;
    while(size<=maxHeaderLine){
        const int c=byte(client,start,now,wait);
        if(c=='\r'){
            if(byte(client,start,now,wait)!='\n')return false;
            out[size]=0;return true;
        }
        if(c<=0||c=='\n'||(c<32&&c!='\t')||size==maxHeaderLine)return false;
        out[size++]=char(c);
    }
    return false;
}
template<class Client,class Clock,class Pause>
bool body(Client& client,char* out,size_t n,uint32_t start,Clock now,Pause wait,size_t limit=maxBody){
    if(!out||(limit!=maxBody&&limit!=maxFastBody)||n<2||n>limit)return false;
    for(size_t i=0;i<n;++i){
        const int c=byte(client,start,now,wait);
        if(c<=0)return false; // String(plainBuf) is NUL-terminated; never accept embedded NUL.
        out[i]=char(c);
    }
    out[n]=0;return true;
}
} // namespace mylo::http_delete_input
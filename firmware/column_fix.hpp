#pragma once
#include "column_model.hpp"
#include <cstring>
#include <cstddef>

namespace mylo::bands {
// Only supports the OV5640 baseline 4:2:2 scan and quantizers measured during
// calibration. Keep one block in RAM and leave original JPEG bytes untouched.
struct Reader {
    const uint8_t* p;
    const uint8_t* end;
    unsigned bits=0,remaining=0;
    bool valid=true;
    bool fill(unsigned count){
        while(remaining<count){
            if(p>=end)return false;
            const unsigned b=*p++;
            if(b==255 && (p>=end||*p++!=0)){valid=false;return 0;}
            bits=(bits<<8)|b;remaining+=8;
        }
        return true;
    }
    unsigned take(unsigned count){
        if(!fill(count)){valid=false;return 0;}
        remaining-=count;
        return (bits>>remaining)&((1u<<count)-1);
    }
    int value(unsigned count){
        if(!count)return 0;
        int v=int(take(count));
        return v<(1<<(count-1))?v+1-(1<<count):v;
    }
};
struct Writer {
    uint8_t* p;
    uint8_t* end;
    unsigned bits=0,remaining=0;
    bool valid=true;
    void put(unsigned v,unsigned count){
        if(!valid)return;
        bits=(bits<<count)|(v&((1u<<count)-1));remaining+=count;
        while(remaining>=8){
            if(end-p<2){valid=false;return;}
            remaining-=8;
            uint8_t b=uint8_t(bits>>remaining);
            *p++=b;if(b==255)*p++=0;
        }
    }
};
struct Huffman {
    const uint8_t* counts=nullptr;
    uint16_t codes[256]{};
    uint8_t lengths[256]{};
    uint16_t fast[256]{};
    void init(const uint8_t* table){
        counts=table+5;
        unsigned code=0,j=16;
        for(int i=0;i<16;++i){
            for(int n=0;n<counts[i];++n){
                auto symbol=counts[j++];
                if(i<8)for(unsigned k=code<<(7-i);k<((code+1)<<(7-i));++k)
                    fast[k]=uint16_t(((i+1)<<8)|symbol);
                codes[symbol]=code++;lengths[symbol]=i+1;
            }
            code<<=1;
        }
    }
    int symbol(Reader& r) const {
        if(r.fill(8)){
            unsigned entry=fast[(r.bits>>(r.remaining-8))&255];
            if(entry){r.remaining-=entry>>8;return entry&255;}
        }
        // Long codes or a short final symbol just before EOI.
        unsigned index=0,base=16;
        for(int i=0;i<16;++i){
            index=index*2+r.take(1);
            if(index<counts[i])return counts[base+index];
            index-=counts[i];base+=counts[i];
        }
        r.valid=false;return 0;
    }
    void emit(Writer& w,int run,int v) const {
        unsigned n=v?32-__builtin_clz(unsigned(v<0?-v:v)):0;
        if(n>15){w.valid=false;return;}
        int id=run*16+int(n);
        if(!lengths[id]){w.valid=false;return;}
        if(lengths[id]+n<=24)
            w.put((unsigned(codes[id])<<n)|(unsigned(v<0?v-1:v)&((1u<<n)-1)),lengths[id]+n);
        else {
            w.put(codes[id],lengths[id]);
            w.put(unsigned(v<0?v-1:v),n);
        }
    }
};
struct Tables {
    Huffman dc[2],ac[2];
    Tables(){
        dc[0].init(layout+138);ac[0].init(layout+171);
        dc[1].init(layout+354);ac[1].init(layout+387);
    }
};
// The calibrated profile stays fixed. Select a conservative strength only
// when independent interleaved row groups both predict reduced residual.
struct StrengthAnalysis {
    static constexpr int weights[]={32,48,64,80,96,112,128,155,192,240,310};
    int64_t score[2][sizeof(weights)/sizeof(weights[0])]{};
    unsigned support[2]{};
    void observe(int half,int column,int previous,const int* values){
        if(previous>=0)return;
        constexpr int horizontal[]={0,1,5,6,14,15,27,28};
        ++support[half];
        for(unsigned i=1;i<8;++i){
            int ac=values[horizontal[i]];
            if(ac < -8)ac=-8;if(ac>8)ac=8;
            for(unsigned j=0;j<sizeof(weights)/sizeof(weights[0]);++j){
                int v=offset_q8[column*8+i]*(previous<=-50?weights[j]:(-previous*weights[j])/50);
                int c=(v+(v<0?-32768:32768))/65536;
                score[half][j]+=int64_t(c)*(2*ac-c);
            }
        }
    }
    int choose() const {
        if(support[0]<128||support[1]<128)return 0;
        int64_t best=0;
        for(unsigned j=0;j<sizeof(weights)/sizeof(weights[0]);++j){
            if(score[0][j]<=128||score[1][j]<=128)continue;
            const auto total=score[0][j]+score[1][j];if(total>best)best=total;
        }
        if(!best)return 0;
        for(unsigned j=0;j<sizeof(weights)/sizeof(weights[0]);++j)
            if(score[0][j]>128&&score[1][j]>128&&10*(score[0][j]+score[1][j])>=9*best)return weights[j];
        return 0;
    }
};
inline bool block(Reader& r,Writer& w,const Huffman& dc,const Huffman& ac,
                  int column,int& previous,int& written,int& dc_sum,int& evidence, int strength, StrengthAnalysis* analysis,int half){
    // Chroma is unchanged. Forward its code and magnitude bits without
    // expanding to 64 coefficients or scanning the zero tail again.
    if(column<0){
        for(int k=0;k<64;){
            const auto& table=k?ac:dc;
            unsigned s=table.symbol(r),n=s&15;
            if(!r.valid)return false;
            w.put(table.codes[s],table.lengths[s]);
            if(n)w.put(r.take(n),n);
            if(k && !s)break;
            if(k && !n && s!=240)return false;
            k+=1+(s>>4);
            if(k>64)return false;
        }
        return r.valid&&w.valid;
    }
    int values[64]{};
    int last=0;
    int delta=r.value(dc.symbol(r));
    for(int k=1;k<64;){
        int symbol=ac.symbol(r);
        if(!symbol)break;
        if(symbol==240){k+=16;if(k>64)return false;continue;}
        k+=symbol>>4;
        if(k>=64||!(symbol&15))return false;
        last=k;
        values[k++]=r.value(symbol&15);
    }
    if(!r.valid)return false;
    if(column>=0){
        previous+=delta;
        if(previous < -1024||previous>1024)return false;
        dc_sum+=previous;
        values[0]=previous;
        // Q[0]=12. Block mean = 128 + DC*12/8. Fade out for bright blocks.
        if(analysis)analysis->observe(half,column,previous,values);
        const int weight=previous<=-50?strength:previous>=0?0:(-previous*strength)/50;
        constexpr int horizontal[]={0,1,5,6,14,15,27,28};
        for(int i=0;i<8;++i){
            int v=offset_q8[column*8+i]*weight;
            const int correction=(v+(v<0?-32768:32768))/65536;
            // Require an actual reduction of horizontal AC energy on this frame.
            if(i && correction){
                const int ac_value=values[horizontal[i]];
                const int clipped=ac_value < -8 ? -8 : ac_value > 8 ? 8 : ac_value;
                evidence+=correction*(2*clipped-correction);
            }
            values[horizontal[i]]-=correction;
            if(correction && horizontal[i]>last)last=horizontal[i];
        }
        delta=values[0]-written;written=values[0];
    }
    dc.emit(w,0,delta);
    int run=0;
    for(int k=1;k<=last;++k){
        if(!values[k]){++run;continue;}
        while(run>=16){ac.emit(w,15,0);run-=16;}
        ac.emit(w,run,values[k]);run=0;
    }
    if(last<63||run)ac.emit(w,0,0);
    return w.valid;
}
struct Stats {
    int dc_sum=0,evidence=0,strength=0;
    int mean() const {return 128+dc_sum*3/(320*240*2);}
    bool useful() const {return strength>0 && evidence>0;}
};
inline size_t correct_pass(const uint8_t* src,size_t length,uint8_t* dest,size_t capacity,
                      Stats& stats,void (*yield_row)(),int strength,StrengthAnalysis* analysis,bool (*keep_going)(void*),void* context){
    stats={};stats.strength=strength;
    if(!src||!dest||length<626||src[0]!=255||src[1]!=216)return 0;
    size_t pos=2;
    while(length-pos>=4&&src[pos]==255&&(src[pos+1]&0xf0)==0xe0){
        size_t size=unsigned(src[pos+2])*256+src[pos+3];
        if(size<2||size>length-pos-2)return 0;
        pos+=size+2;
    }
    if(length-pos<sizeof layout+2)return 0;
    auto* header=src+pos;
    // Some camera files have SOF0 before DHT instead of after.
    if(std::memcmp(header,layout,sizeof layout)!=0 &&
       (std::memcmp(header,layout,138)||std::memcmp(header+138,layout+570,19)||
        std::memcmp(header+157,layout+138,432)||std::memcmp(header+589,layout+589,14)))return 0;
    pos+=sizeof layout;
    if(capacity<pos+2)return 0;
    std::memcpy(dest,src,pos);
    static const Tables tables;
    Reader r{src+pos,src+length-2};
    Writer w{dest+pos,dest+capacity};
    int previous=0,written=0;
    for(int y=0;y<240;++y){
        if(keep_going && !keep_going(context))return 0;
        for(int x=0;x<320;x+=2){
            for(int i=0;i<4;++i){
                const int chroma=i>=2;
                if(!block(r,w,tables.dc[chroma],tables.ac[chroma],chroma?-1:x+i,previous,written,
                          stats.dc_sum,stats.evidence,strength,analysis,(y/8)%2))return 0;
            }
        }
        if(yield_row && y%8==7)yield_row();
    }
    if(r.p!=r.end||r.p[0]!=255||r.p[1]!=217)return 0;
    if(w.remaining)w.put(255,8-w.remaining);
    if(!w.valid||w.end-w.p<2)return 0;
    *w.p++=255;*w.p++=217;
    return size_t(w.p-dest);
}
inline size_t correct(const uint8_t* src,size_t length,uint8_t* dest,size_t capacity,
                      Stats& stats,void (*yield_row)()=nullptr,bool (*keep_going)(void*)=nullptr,void* context=nullptr){
    StrengthAnalysis analysis;
    auto n=correct_pass(src,length,dest,capacity,stats,yield_row,0,&analysis,keep_going,context);
    if(!n)return 0;
    // Preserve qualified legacy dark-frame behavior exactly.
    int strength=stats.mean()<=60?310:analysis.choose();
    if(!strength)return n;
    return correct_pass(src,length,dest,capacity,stats,yield_row,strength,nullptr,keep_going,context);
}
}


#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>

namespace mylo {
// One bit per possible MYLO_###### original (125000 bytes at most).
// Always rebuilt from FAT after boot. Never used to allocate new filenames.
class GalleryIndex {
    std::vector<std::uint32_t> words_;
    std::uint32_t newest_=0;
    bool ready_=false;
public:
    bool ready() const {return ready_;}
    void begin() {
        ready_=false;
        newest_=0;
        words_.assign(1000000/32,0);
    }
    void finish() {ready_=true;}
    void mark(std::uint32_t id,bool present=true) {
        if(!id || id>=1000000 || words_.empty())return;
        auto& word=words_[id/32];
        auto bit=std::uint32_t(1)<<(id%32);
        if(present) {word|=bit;newest_=std::max(newest_,id);}
        else word&=~bit;
    }
    template<class Emit>
    void page(std::uint32_t before,std::size_t limit,Emit emit) const {
        if(!ready_||before<=1||!limit)return;
        auto id=std::min(newest_,before-1);
        while(id){
            const auto word=words_[id/32];
            if(word && (word&(std::uint32_t(1)<<(id%32)))) {
                emit(id);
                if(!--limit)return;
            }
            if(!word) id-=id%32;
            if(id)--id;
        }
    }
};
}

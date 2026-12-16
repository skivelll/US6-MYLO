#include "mylo/settings.hpp"
#include "test.hpp"
#include <vector>
using namespace mylo;
#include <cstdio>
int main(int argc,char** argv){
    if(argc==2 && !strcmp(argv[1],"palette")){
        for(uint8_t i=0;i<6;++i){
            recipe_bank().slots[0]={"Check",i,{-8,16,18,23}};
            for(unsigned v=0;v<65536;v+=17){
                uint16_t pixel=uint16_t(v);
                if(!filter_rgb565(FilterId(6),&pixel,&pixel,1))return 1;
                std::printf("%u\n",unsigned(pixel));
            }
        }
        return 0;
    }
    RecipeBank sample{};
    sample.generation=7;
    sample.slots[0]={"Клён",2,{-100,25,57,100}};
    auto bytes=encode_bank(sample);
    test("myr1_python_crc_and_every_single_byte_corruption",[&]{
        CHECK(recipe_crc(bytes)==0x164abc2fu);
        RecipeBank read{};
        CHECK(decode_bank(bytes,read));
        CHECK(encode_bank(read)==bytes);
        for(unsigned i=0;i<bytes.size();++i){
            auto damaged=bytes;damaged[i]^=1;
            CHECK(!decode_bank(damaged,read));CHECK(encode_bank(read)==bytes);
        }
    });
    test("correct_crc_does_not_bypass_validation",[&]{
        RecipeBank parsed{};
        for(auto invalid:{Recipe{" Bad"},Recipe{"Bad "},Recipe{"X/Y"},Recipe{"ё",6},
                          Recipe{"XX",1,{-101}},Recipe{"",0,{1}},Recipe{"01234567890123456"},
                          Recipe{"X\0Y"},Recipe{"\xd0"}}){
            auto b=sample;b.slots[3]=invalid;
            CHECK(!decode_bank(encode_bank(b),parsed));
        }
        CHECK(recipe_valid(Recipe{"ЯЯЯЯЯЯЯЯЯЯЯЯЯЯЯЯ"}));
    });
    test("atomic_fallback_and_generation_wrap",[&]{
        RecipeBank selected{},prev=sample,next=sample;
        prev.generation=0xffffffff;next.generation=0;
        auto a=encode_bank(prev),b=encode_bank(next);
        CHECK(newest_bank(a,b,selected)==1);
        b[0]=0;CHECK(newest_bank(a,b,selected)==0);CHECK(selected.generation==prev.generation);
        a[0]=0;CHECK(newest_bank(a,b,selected)==-1);CHECK(!selected.slots[0].name[0]);
    });
    test("sparse_navigation_settings_and_slot_removal",[&]{
        auto& bank=recipe_bank();bank.slots[2]=sample.slots[0];
        const auto id=FilterId(8);
        CHECK(next_filter(FilterId::Clean,-1)==id);
        CHECK(next_filter(FilterId::Mono,1)==id);
        CHECK(next_filter(id,1)==FilterId::Clean);
        CHECK(!strcmp(filter_name(id),"Клён"));
        Settings s;s.filter=id;const auto stored=encode_settings(s);
        CHECK(decode_settings(stored).filter==id);
        bank={};CHECK(decode_settings(stored).filter==FilterId::Clean);
        CHECK(!filter_name(id));
    });
    test("neutral_recipe_matches_every_rgb565_value_on_all_six_bases",[]{
        std::vector<uint16_t> input(65536),a(65536),b(65536);
        for(unsigned i=0;i<input.size();++i)input[i]=uint16_t(i);
        for(uint8_t i=0;i<6;++i){
            recipe_bank().slots[3]={"Look",i};
            CHECK(filter_rgb565(FilterId(i),input.data(),a.data(),input.size()));
            CHECK(filter_rgb565(FilterId(9),input.data(),b.data(),input.size()));
            CHECK(a==b);
        }
        recipe_bank().slots[3]={"Red",0,{0,0,0,100}};
        uint16_t v=0;
        CHECK(filter_rgb565(FilterId(9),&v,&v,1));
        CHECK(v==(7u<<11));recipe_bank()={};
    });
}

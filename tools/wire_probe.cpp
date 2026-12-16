#include "../firmware/direct_wire.hpp"
#include <iostream>
#include <io.h>
#include <fcntl.h>
#include <array>
struct PipeSink{
  int availableForWrite(){return 57;}
  size_t write(const uint8_t* data,size_t size){
    auto count=size>43?43:size;
    std::cout.write(reinterpret_cast<const char*>(data),count);
    return count;
  }
};
int main(){
    _setmode(_fileno(stdin),_O_BINARY);
    _setmode(_fileno(stdout),_O_BINARY);
    mylo::direct::Wire w;
    PipeSink sink;
    char b;
    while(std::cin.get(b)){
        if(!w.feed(uint8_t(b),1))continue;
        uint32_t n;
        std::array<char,8192> a;
        while(std::cin.read(reinterpret_cast<char*>(&n),4) && n){
            if(n>a.size())return 2;
            if(!std::cin.read(a.data(),n))return 3;
            if(!w.send(w.sequence(),a.data(),n,2))return 4;
            while(w.busy())if(!w.pump(sink,2,151))return 5;
        }
    }
    return w.errors()?1:0;
}

#include "../firmware/column_fix.hpp"
#include <fstream>
#include <vector>
#include <iostream>
#include <iterator>
int main(int argc,char** argv){
    if(argc!=3)return 1;
    std::ifstream input(argv[1],std::ios::binary);
    std::vector<uint8_t> src((std::istreambuf_iterator<char>(input)),{}),dst(src.size()+262144);
    if(src.size()<630)return 2;
    using mylo::bands::correct;
    mylo::bands::Stats stats;
    if(correct(src.data(),src.size(),dst.data(),630,stats)||
       correct(src.data(),src.size()-10,dst.data(),dst.size(),stats))return 3;
    auto n=correct(src.data(),src.size(),dst.data(),dst.size(),stats);
    if(!n)return 4;
    std::cout<<stats.mean()<<" "<<stats.evidence<<" "<<stats.useful()<<"\n";
    if(!stats.useful()){dst=src;n=src.size();}
    std::ofstream out(argv[2],std::ios::binary);
    out.write(reinterpret_cast<char*>(dst.data()),n);
    return out?0:5;
}

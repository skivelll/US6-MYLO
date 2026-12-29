#pragma once
#include <array>
#include <cstddef>
namespace mylo::hwtest {
struct FileSpec {const char* name;size_t size;const char* digest;};
inline constexpr char source[]="2bf044c182c4d12da26333dd2e748d1f";
inline constexpr char marker[]="67ffab664ad24f5ff0809db1e374e206";
inline constexpr unsigned highwater=4;
inline constexpr std::array<FileSpec,7> album={{
    {"KEEP.TXT",70,"eb211b11f0b0871a17b0af14d936124b64ec10744c0c32e9e2d5d21edfaa585f"},
    {"MYLO_000001.JPG",22210,"cf5a84afce55451de8b59d5452ed8d22ba75e2a7038128c3f14225f8a58d4624"},
    {"MYLO_000002.JPG",24688,"8761f57ef851a27e0cb4a3f98d2002080a821a5cdcc05df5ed4d0d3853f2a7e7"},
    {"MYLO_000002.M02",304,"7453c9cbbe7b5d23250cb3bb53b620fa66875a3e0c220f5e572103418a708b53"},
    {"MYLO_000002_EDIT_0001.JPG",16030,"dd525dee1d49f7d00ecef77987426d35e4482c90d392ce4ce5c2a04e695066da"},
    {"MYLO_000003.JPG",22375,"c5aac27205a8460a86b9298285df17f0852b2ce96a7a63eb01407998949abfcb"},
    {"MYLO_000004.JPG",25551,"b539da661834eac39c488fe8e8e4470942e6f33cd4df39b97690a3f5541fcb20"},
}};
}

#pragma once
#include "mylo/sleep_wake_trace.hpp"
#include <cstdio>
#include <string_view>

namespace mylo::wake_export {
namespace trace=mylo::wake_trace;
inline constexpr std::size_t capacity=6144;

// One formatter for the already captured archive, identical serial and HTTP fields.
template<class Sink> void print(const trace::Ring& wake_archive,Sink& target) {
    const auto newest=trace::latest(wake_archive);
    unsigned count=0;
    for(const auto& e:wake_archive)if(trace::valid(e))++count;
    target.printf("SLEEP_R9 count=%u capacity=11 schema=2\n",count);
    if(newest==wake_archive.size())return;
    for(std::size_t i=1;i<=wake_archive.size();++i) {
        const auto& e=wake_archive[(newest+i)%wake_archive.size()];
        if(!trace::valid(e))continue;
        target.printf("SLEEP_R9 id=%lu reset=%lu wake=%lu raw=%08lx ext1=%08lx seq=%lu rv=%lu retained=%08lx/%lu/%lu/%lu/%08lx pads=%08lx/%08lx hold=%08lx pd=%08lx buttons=%04lx wire=%02lx arm=%lu exit=%lu display=%lu touch=%lu us=%lu/%lu/%lu/%lu/%lu/%lu enter_seq=%lu reads=",
            (unsigned long)e[trace::Serial],(unsigned long)e[trace::Reset],(unsigned long)e[trace::Wake],
            (unsigned long)e[trace::RawWake],(unsigned long)e[trace::Ext1],(unsigned long)e[trace::Seq],
            (unsigned long)e[trace::RetainedState],(unsigned long)e[trace::RetainedTag],
            (unsigned long)e[trace::RetainedRevision],(unsigned long)e[trace::RetainedFlags],
            (unsigned long)e[trace::RetainedIr],(unsigned long)e[trace::RetainedCheck],
            (unsigned long)e[trace::BootPad],(unsigned long)e[trace::PhotoPad],
            (unsigned long)e[trace::PadHold],(unsigned long)e[trace::RtcPower],(unsigned long)e[trace::Samples],
            (unsigned long)e[trace::WireFlags],(unsigned long)e[trace::Arm],(unsigned long)e[trace::Exit],
            (unsigned long)e[trace::Display],(unsigned long)e[trace::Touch],(unsigned long)e[trace::StartUs],
            (unsigned long)e[trace::WireUs],(unsigned long)e[trace::ProbeUs],(unsigned long)e[trace::PowerUs],
            (unsigned long)e[trace::EnterUs],(unsigned long)e[trace::DisplayUs],(unsigned long)e[trace::EnterSeq]);
        for(unsigned j=0;j<e[trace::ReadCount];++j)
            target.printf("%s%08lx",j?",":"",(unsigned long)e[trace::ReadBase+j]);
        target.printf("\n");
    }
}

// Buffer owned by the request, never used in sleep or the capture path.
class BoundedText {
    char* out_;
    std::size_t cap_,size_=0;
    bool ok_;
public:
    BoundedText(char* out,std::size_t cap):out_(out),cap_(cap),ok_(out&&cap) {
        if(ok_)out_[0]=0;
    }
    unsigned printf(const char* plain){return printf("%s",plain);}
    template<class... Ts> unsigned printf(const char* fmt,Ts... xs) {
        if(!ok_)return 0;
        const int n=std::snprintf(out_+size_,cap_-size_,fmt,xs...);
        if(n<0||std::size_t(n)>=cap_-size_){ok_=false;return 0;}
        size_+=std::size_t(n);return unsigned(n);
    }
    std::size_t size() const { return ok_?size_:0; }
};
// Caller and recorder are both the main-loop task: the const archive cannot
// change during this synchronous call; no lock, copy of RTC, or write required.
inline std::size_t render(const trace::Ring& ring,char* out,std::size_t cap) {
    BoundedText target(out,cap);print(ring,target);return target.size();
}
// Additional checks on top of existing manual-AP, local-IP and exact Host guard.
inline int request_status(bool get,unsigned args,std::string_view origin,std::string_view site,
                          std::string_view expected,std::string_view expected_port) {
    if(!get)return 405;
    if(args)return 400;
    if(!origin.empty()&&origin!=expected&&origin!=expected_port)return 403;
    if(!site.empty()&&site!="none"&&site!="same-origin")return 403;
    return 200;
}
}

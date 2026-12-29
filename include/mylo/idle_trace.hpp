#pragma once
#include <array>
#include <cstdint>
#include <cstdio>

namespace mylo::idle {
enum class TraceKind : std::uint8_t { Reset, Summary, Event };
struct TraceRecord {
    std::uint32_t at=0, idle_ms=0;
    std::uint16_t work=0;
    std::uint8_t source=0, flags=0, input=0, action=0, output=0;
    std::uint8_t reason=0, supply=0;
};

// Fixed-size RAM only. The newest records replace the oldest ones; no SD,
// Preferences, filesystem, or blocking output is used by this type.
template<std::size_t Capacity=64>
class TraceRing {
    static_assert(Capacity>0);
    std::array<TraceRecord,Capacity> records_{};
    std::size_t head_=0,size_=0;
    std::uint32_t dropped_=0;
public:
    void push(const TraceRecord& record) {
        records_[(head_+size_)%Capacity]=record;
        if(size_<Capacity) ++size_;
        else { head_=(head_+1)%Capacity; if(dropped_!=UINT32_MAX) ++dropped_; }
    }
    std::size_t size() const { return size_; }
    std::uint32_t dropped() const { return dropped_; }
    const TraceRecord& at(std::size_t index) const { return records_[(head_+index)%Capacity]; }
    int format(std::size_t index,char* line,std::size_t capacity) const {
        if(index>=size_||!line||!capacity)return 0;
        const auto& r=at(index);
        const int n=std::snprintf(line,capacity,"IDLE_TRACE t=%lu idle=%lu work=%u src=%u flags=%u input=%u action=%u output=%u reason=%u p=%u\n",
            static_cast<unsigned long>(r.at),static_cast<unsigned long>(r.idle_ms),unsigned(r.work),unsigned(r.source),
            unsigned(r.flags),unsigned(r.input),unsigned(r.action),unsigned(r.output),unsigned(r.reason),unsigned(r.supply));
        return n>0 && std::size_t(n)<capacity?n:0;
    }
    template<class Sink>
    std::size_t dump(Sink& sink) const {
        std::size_t count=0;
        for(std::size_t i=0;i<size_;++i) {
            char line[160];
            const int n=format(i,line,sizeof line);
            if(n>0) { sink.write(reinterpret_cast<const std::uint8_t*>(line),static_cast<std::size_t>(n));++count; }
        }
        return count;
    }
};

// Copy once per request so concurrent additions cannot shift the export cursor.
template<std::size_t N> class TraceExport {
    TraceRing<N> snapshot{};
    std::size_t cursor=0;
public:
    void start(const TraceRing<N>& ring){snapshot=ring;cursor=0;}
    void cancel(){cursor=snapshot.size();}
    template<class Sink> void tick(Sink& sink,bool ready){
        if(cursor>=snapshot.size())return;
        if(!ready){cancel();return;}
        char line[160];
        const int n=snapshot.format(cursor,line,sizeof line);
        if(n<=0){cancel();return;}
        const auto len=std::size_t(n);
        if(sink.availableForWrite()>=len &&
           sink.write(reinterpret_cast<const std::uint8_t*>(line),len)==len)++cursor;
    }
};
}

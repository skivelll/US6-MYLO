#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace mylo {
// Caller serializes buffer operations; only one consumer peeks/consumes.
// A full queue drops the whole offered
// chunk; logging must never wait for an absent host or consume unbounded RAM.
class DiagnosticBuffer {
public:
    // Full status includes five USB traces, power snapshots and up to 15 AP stations.
    static constexpr std::size_t capacity=12288;
    std::size_t append(const std::uint8_t* bytes,std::size_t count) {
        if(!count) return 0;
        if(!bytes || count>capacity-size_) {
            const auto remaining=std::numeric_limits<std::uint32_t>::max()-dropped_;
            dropped_+=static_cast<std::uint32_t>(std::min(count,std::size_t(remaining)));
            return 0;
        }
        for(std::size_t i=0;i<count;++i) data_[(head_+size_+i)%capacity]=bytes[i];
        size_+=count;return count;
    }
    std::size_t peek(std::uint8_t* bytes,std::size_t maximum) const {
        if(!bytes) return 0;
        const auto count=std::min(maximum,size_);
        for(std::size_t i=0;i<count;++i) bytes[i]=data_[(head_+i)%capacity];
        return count;
    }
    void consume(std::size_t count) {
        count=std::min(count,size_);head_=(head_+count)%capacity;size_-=count;
    }
    std::size_t size() const {return size_;}
    std::uint32_t dropped() const {return dropped_;}
private:
    std::array<std::uint8_t,capacity> data_{};
    std::size_t head_=0,size_=0;
    std::uint32_t dropped_=0;
};

// Queue may lock each peek/consume separately. Only this consumer writes the
// sink, and only bytes fitting its advertised FIFO space are offered. USB calls
// happen outside queue locks. Partial/zero writes leave unsent data queued.
template<class Queue,class Sink>
std::size_t pump_diagnostics(Queue& queue,Sink& sink,std::size_t budget=256) {
    std::uint8_t bytes[64];std::size_t sent=0;
    for(unsigned calls=0;calls<4 && sent<budget;++calls) {
        const auto space=sink.availableForWrite();
        if(space<=0) break;
        const auto maximum=std::min({std::size_t(space),sizeof(bytes),budget-sent});
        const auto count=queue.peek(bytes,maximum);
        if(!count) break;
        const auto written=sink.write(bytes,count);
        if(written>count || written==0) break;
        queue.consume(written);sent+=written;
        if(written<count) break;
    }
    return sent;
}
}

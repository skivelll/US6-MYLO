#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace mylo {
// A PC-mode byte stream must never be interpreted as one-byte diagnostics.
// A later line-down/unmount epoch, or a sampled disconnected line, opens
// only the handshake, not the parser. ACK proves a fresh stream boundary.
class ConsoleHandoff {
public:
    void begin(std::uint32_t epoch,bool connected) {
        epoch_=epoch;phase_=connected?Phase::Boundary:Phase::Drain;
    }
    void reset(){phase_=Phase::Idle;}
    template<class Io>
    bool tick(bool link,Io& io) {
        if(phase_==Phase::Idle)return false;
        const auto epoch=io.epoch();
        if(epoch!=epoch_){epoch_=epoch;phase_=Phase::Drain;}
        if(!link)return true;
        if(!io.connected()){phase_=Phase::Drain;drain(io);return true;}
        if(phase_==Phase::Boundary){drain(io);return true;}
        if(phase_==Phase::Drain){
            drain(io);
            if(io.available()>0)return true;
            // A per-boundary nonce is stream framing, not authorization.
            char token[17];
            const auto a=io.random_word(),b=io.random_word();
            std::snprintf(token,sizeof token,"%08lx%08lx",(unsigned long)a,(unsigned long)b);
            std::snprintf(marker_,sizeof marker_,"\nCONSOLE_READY epoch=%lu token=%s\n",(unsigned long)epoch_,token);
            std::snprintf(ack_,sizeof ack_,"!MYLO-CONSOLE %s\n",token);
            offset_=matched_=0;phase_=Phase::Ready;
        }else if(phase_==Phase::Ready){
            drain(io);
            if(io.available()>0)return true;
        }
        if(phase_==Phase::Ready){
            const auto remaining=std::strlen(marker_)-offset_;
            const auto size=std::min(remaining,io.space());
            if(size)offset_+=std::min(size,io.write(marker_+offset_,size));
            io.flush();
            if(offset_==std::strlen(marker_))phase_=Phase::Ack;
            return true;
        }
        io.flush(); // READY may still be in the FIFO while the host waits.
        // Discard every byte except an exact echo of the current marker's
        // nonce. After it, leave later bytes for the next normal console tick.
        for(unsigned n=0;n<256&&io.available()>0;++n){
            const auto c=io.read();if(c<0)break;
            if(c==ack_[matched_])++matched_;
            else matched_=c=='!'?1:0;
            if(ack_[matched_]=='\0'){
                if(io.connected()&&io.epoch()==epoch_)phase_=Phase::Idle;
                else phase_=Phase::Drain;
                break;
            }
        }
        return true;
    }
private:
    enum class Phase {Idle,Boundary,Drain,Ready,Ack};
    template<class Io> static void drain(Io& io) {
        for(unsigned n=0;n<2048&&io.available()>0;++n)if(io.read()<0)break;
    }
    Phase phase_=Phase::Idle;
    std::uint32_t epoch_=0;
    char marker_[64]{},ack_[32]{};
    std::size_t offset_=0,matched_=0;
};
}

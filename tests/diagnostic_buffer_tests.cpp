#include "mylo/diagnostic_buffer.hpp"
#include "test.hpp"
#include <string>
#include <vector>
using namespace mylo;
namespace {
std::size_t put(DiagnosticBuffer& queue,const std::string& text) {
    return queue.append(reinterpret_cast<const std::uint8_t*>(text.data()),text.size());
}
struct Sink {
    int space=64;std::size_t maximum_write=64;
    unsigned calls=0;std::vector<std::size_t> offered;std::string received;
    DiagnosticBuffer* producer_during_write=nullptr;
    int availableForWrite() const {return space;}
    std::size_t write(const std::uint8_t* bytes,std::size_t count) {
        CHECK(count<=std::size_t(space));CHECK(count<=64);++calls;offered.push_back(count);
        const auto accepted=std::min(count,maximum_write);
        if(producer_during_write) {
            CHECK(put(*producer_during_write,"later")==5);producer_during_write=nullptr;
        }
        received.append(reinterpret_cast<const char*>(bytes),accepted);return accepted;
    }
};
}
int main() {
    test("diagnostics_offline_is_bounded_and_drops_whole_chunks",[]{
        DiagnosticBuffer queue;Sink sink;sink.space=0;
        CHECK(put(queue,std::string(DiagnosticBuffer::capacity-96,'a'))==DiagnosticBuffer::capacity-96);
        for(int i=0;i<100;++i)CHECK(put(queue,std::string(200,'b'))==0);
        CHECK(queue.size()==DiagnosticBuffer::capacity-96);CHECK(queue.dropped()==20000);
        CHECK(pump_diagnostics(queue,sink)==0);CHECK(sink.calls==0);
        sink.space=-1;CHECK(pump_diagnostics(queue,sink)==0);CHECK(sink.calls==0);
    });
    test("diagnostics_connected_drain_obeys_space_byte_and_call_budgets",[]{
        DiagnosticBuffer queue;put(queue,std::string(1000,'x'));Sink sink;
        CHECK(pump_diagnostics(queue,sink)==256);CHECK(sink.calls==4);CHECK(queue.size()==744);
        sink.space=7;sink.calls=0;CHECK(pump_diagnostics(queue,sink,19)==19);
        CHECK(sink.calls==3);CHECK(sink.offered.back()==5);CHECK(queue.size()==725);
    });
    test("diagnostics_partial_and_zero_writes_retain_exact_unsent_bytes",[]{
        DiagnosticBuffer queue;put(queue,"abcdefghij");Sink sink;sink.maximum_write=3;
        CHECK(pump_diagnostics(queue,sink)==3);CHECK(sink.calls==1);CHECK(queue.size()==7);
        sink.maximum_write=0;CHECK(pump_diagnostics(queue,sink)==0);CHECK(queue.size()==7);
        sink.maximum_write=64;CHECK(pump_diagnostics(queue,sink)==7);
        CHECK(sink.received=="abcdefghij");CHECK(queue.size()==0);
    });
    test("diagnostics_ring_wrap_preserves_fifo_after_many_producer_chunks",[]{
        DiagnosticBuffer queue;Sink sink;std::string expected;
        for(int round=0;round<100;++round) {
            const auto chunk=std::string(100,char('a'+round%26));CHECK(put(queue,chunk)==chunk.size());expected+=chunk;
            CHECK(pump_diagnostics(queue,sink,73)==73);
        }
        while(queue.size())CHECK(pump_diagnostics(queue,sink)>0);
        CHECK(sink.received==expected);CHECK(queue.dropped()==0);
    });
    test("diagnostics_reconnect_drains_accepted_data_without_replaying_dropped_records",[]{
        DiagnosticBuffer queue;Sink sink;sink.space=0;
        const std::string expected(DiagnosticBuffer::capacity,'k');CHECK(put(queue,expected)==DiagnosticBuffer::capacity);
        CHECK(put(queue,"DROPPED")==0);CHECK(pump_diagnostics(queue,sink)==0);
        sink.space=23;while(queue.size())CHECK(pump_diagnostics(queue,sink)>0);
        CHECK(sink.received==expected);CHECK(queue.dropped()==7);
    });
    test("diagnostics_invalid_inputs_and_oversized_chunks_do_not_corrupt_queue",[]{
        DiagnosticBuffer queue;CHECK(queue.append(nullptr,0)==0);CHECK(queue.append(nullptr,7)==0);
        CHECK(put(queue,std::string(DiagnosticBuffer::capacity+1,'q'))==0);CHECK(put(queue,"ok")==2);
        std::uint8_t bytes[4]{};CHECK(queue.peek(nullptr,4)==0);CHECK(queue.peek(bytes,4)==2);
        CHECK(bytes[0]=='o'&&bytes[1]=='k');queue.consume(100);CHECK(queue.size()==0);
        CHECK(queue.dropped()==DiagnosticBuffer::capacity+8);
    });
    test("diagnostics_producer_during_sink_write_cannot_overwrite_unconsumed_data",[]{
        DiagnosticBuffer queue;Sink sink;put(queue,"early");sink.producer_during_write=&queue;
        CHECK(pump_diagnostics(queue,sink)==10);CHECK(sink.received=="earlylater");
        CHECK(queue.size()==0);CHECK(queue.dropped()==0);
    });
}

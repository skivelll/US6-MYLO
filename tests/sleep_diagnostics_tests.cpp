#include "mylo/sleep_diagnostics.hpp"
#include "test.hpp"
#include <cstdint>
#include <limits>

int main() {
    using namespace mylo::sleepdiag;
    test("RTC record rejects legacy, partial and corrupt payloads", [] {
        Record old{}; old.tag=magic; old.revision=version-1;
        CHECK(!valid(old));
        Record partial{}; partial.tag=magic; partial.revision=version;
        CHECK(!valid(partial));
        auto good=seal(Record{}); good.errors=3;
        CHECK(!valid(good));
    });
    test("RTC counters preserve integrity and saturate", [] {
        auto initial=seal(Record{});
        Counters counters(initial); CHECK(counters.recovered());
        counters.probe(Exit::PmuReadFailed); counters.probe(Exit::UsbConfirmed);
        CHECK(counters.record().probes==2);
        CHECK(counters.record().errors==1&&counters.record().usb==1);
        CHECK(valid(counters.record()));
        auto max=seal(Record{});max.probes=max.usb=max.errors=std::numeric_limits<std::uint32_t>::max();max=seal(max);
        Counters saturated(max);saturated.probe(Exit::UsbConfirmed);
        CHECK(saturated.record().probes==max.probes&&saturated.record().usb==max.usb&&saturated.record().errors==max.errors);
    });
    test("RTC classifies 8250 successful absent cycles exactly once", [] {
        Counters counters(seal(Record{}));
        for (unsigned n=0;n<8250;++n) counters.probe(Exit::NoUsbSleep);
        CHECK(counters.record().probes==8250);
        CHECK(counters.record().no_usb_sleep==8250);
        CHECK(counters.record().usb==0&&counters.record().errors==0);
        CHECK(counters.record().last_exit==static_cast<std::uint32_t>(Exit::NoUsbSleep));
        CHECK(valid(counters.record()));
    });
    test("RTC failure, USB, BOOT and rejected sleep each count once", [] {
        Counters counters(seal(Record{}));
        counters.probe(Exit::PmuReadFailed);
        counters.probe(Exit::UsbConfirmed);
        counters.probe(Exit::Button);
        counters.probe(Exit::WakeArmFailed);
        counters.probe(Exit::SleepRejected);
        CHECK(counters.record().probes==5);
        CHECK(counters.record().no_usb_sleep==0);
        CHECK(counters.record().usb==1&&counters.record().errors==3);
        CHECK(valid(counters.record()));
    });
    test("corrupt retained state is not trusted and next event starts clean", [] {
        auto damaged=seal(Record{});damaged.probes=17;
        Counters recovered(damaged);CHECK(!recovered.recovered());
        recovered.probe(Exit::NoUsbSleep);
        CHECK(recovered.record().probes==1&&recovered.record().errors==0);
        CHECK(valid(recovered.record()));
    });
    test("failed deep sleep reclassifies one event without double counting", [] {
        Counters counters(seal(Record{}));
        counters.probe(Exit::NoUsbSleep);
        counters.sleep_returned();
        CHECK(counters.record().probes==1&&counters.record().no_usb_sleep==1);
        CHECK(counters.record().errors==1);
        CHECK(counters.record().last_exit==static_cast<std::uint32_t>(Exit::SleepRejected));
        CHECK(valid(counters.record()));
    });
}

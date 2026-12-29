#pragma once

#include <cstdint>
#include <limits>

namespace mylo::sleepdiag {

// Plain fixed-width record suitable for RTC_DATA_ATTR. It intentionally has no
// pointers, dynamic storage, or platform dependencies. A record is trusted only
// when every field and its checksum validate.
inline constexpr std::uint32_t magic = 0x4d375254u; // M7RT
inline constexpr std::uint32_t version = 1;

enum class Exit : std::uint32_t {
    NoUsbSleep = 0,
    Button = 1,
    UsbConfirmed = 2,
    PmuReadFailed = 3,
    PmuUnexpected = 4,
    WakeArmFailed = 5,
    InvalidRecord = 6,
    SleepRejected = 7,
    Count = 8
};

struct Record {
    std::uint32_t tag = 0;
    std::uint32_t revision = 0;
    std::uint32_t probes = 0;
    std::uint32_t no_usb_sleep = 0;
    std::uint32_t usb = 0;
    std::uint32_t errors = 0;
    std::uint32_t last_exit = 0;
    std::uint32_t checksum = 0;
};

inline constexpr std::uint32_t checksum(const Record& r) {
    return r.tag ^ r.revision ^ r.probes ^ r.no_usb_sleep ^ r.usb ^ r.errors ^ r.last_exit ^ 0x91c4e72bu;
}

inline constexpr bool valid(const Record& r) {
    return r.tag == magic && r.revision == version &&
        r.last_exit < static_cast<std::uint32_t>(Exit::Count) &&
        r.checksum == checksum(r);
}

inline constexpr Record seal(Record r) {
    r.tag = magic;
    r.revision = version;
    r.checksum = checksum(r);
    return r;
}

inline constexpr std::uint32_t saturating_increment(std::uint32_t value) {
    return value == std::numeric_limits<std::uint32_t>::max() ? value : value + 1;
}

class Counters {
public:
    // Invalid, partial, or old-version records are discarded, never interpreted
    // as current evidence. Caller must route invalid input to the normal startup.
    explicit constexpr Counters(const Record& input) : record_(valid(input) ? input : Record{}) {}

    constexpr bool recovered() const { return valid(record_); }
    constexpr const Record& record() const { return record_; }

    constexpr void probe(Exit result) {
        record_.probes = saturating_increment(record_.probes);
        if (result == Exit::NoUsbSleep) record_.no_usb_sleep = saturating_increment(record_.no_usb_sleep);
        if (result == Exit::UsbConfirmed) record_.usb = saturating_increment(record_.usb);
        if (result == Exit::PmuReadFailed || result == Exit::PmuUnexpected ||
            result == Exit::WakeArmFailed || result == Exit::InvalidRecord ||
            result == Exit::SleepRejected)
            record_.errors = saturating_increment(record_.errors);
        record_.last_exit = static_cast<std::uint32_t>(result);
        record_ = seal(record_);
    }

    // A deep-sleep API that unexpectedly returns means the same probe failed;
    // reclassify its last event without incrementing any count a second time.
    constexpr void sleep_returned() {
        if (record_.probes != 0) {
            record_.last_exit = static_cast<std::uint32_t>(Exit::SleepRejected);
            record_.errors = saturating_increment(record_.errors);
            record_ = seal(record_);
        }
    }

private:
    Record record_{};
};

} // namespace mylo::sleepdiag

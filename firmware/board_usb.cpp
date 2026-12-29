#include "board_usb.h"
#include "board_diagnostics.h"
#if defined(MYLO_USB_CDC_TX_NOTIFY_BYPASS) && MYLO_USB_CDC_TX_NOTIFY_BYPASS
#include "usb_tx_notify.h"
#endif
#include "mylo/usb_link.hpp"
#include <Arduino.h>
#include <tusb.h>
#include <cstdio>
#include <cstring>

namespace mylo::board {
namespace {
UsbLinkPolicy policy;
std::uint32_t detach_requests=0,attach_requests=0,event_sequence=0;
bool have_mount=false,previous_mount=false;
PowerStatus observed_power{};
struct LinkTrace {
    bool present=false,mounted=false,known=false;
    int driver_result=-1; // -1 means observation only
    std::uint32_t sequence=0,uptime_ms=0;
    const char* reason="none";
    PowerStatus power{};
    UsbProgress progress{};
};
LinkTrace last_detach{},last_attach{},last_unmount{},last_abort{},last_active_abort{};
#if defined(MYLO_USB_CDC_TX_NOTIFY_BYPASS) && MYLO_USB_CDC_TX_NOTIFY_BYPASS
UsbTxNotifyCounts last_active_abort_tx{};
#endif
bool reliable_source(const PowerStatus& p) {
    return p.available&&!p.control_error&&p.source!=PowerSource::Unknown;
}
void remember(LinkTrace& trace,const char* reason,bool mounted,const UsbProgress& progress,int driver_result=-1) {
    trace={true,mounted,reliable_source(observed_power),driver_result,++event_sequence,millis(),
        reason,observed_power,progress};
}
void log_trace(const char* kind,const LinkTrace& t) {
    if(!t.present) {
        Diagnostics.printf("USB_LINK_SAVED event=%s present=0\n",kind);return;
    }
    const auto& p=t.power;const auto& q=t.progress;
    char line[480];
    const int n=std::snprintf(line,sizeof line,
        "USB_LINK_SAVED event=%s present=1 sequence=%lu uptime_ms=%lu reason=%s driver_result=%d"
        " power_known=%d source=%u power_available=%d hold_verified=%d control_error=%d fault_current=%02x"
        " mounted=%d pc_mode=%d active=%d cdc_fifo_bytes=%lu photo_fifo_payload_bytes=%lu photo_size=%lu last_tx_ms=%lu\n",
        kind,(unsigned long)t.sequence,(unsigned long)t.uptime_ms,t.reason,t.driver_result,
        t.known,unsigned(p.source),p.available,p.charge_inhibited&&!p.control_error,p.control_error,unsigned(p.fault_current),
        t.mounted,q.pc_mode,q.active,(unsigned long)q.queued_bytes,(unsigned long)q.photo_bytes,
        (unsigned long)q.photo_size,(unsigned long)q.last_tx_ms);
    if(n>0 && unsigned(n)<sizeof line)Diagnostics.write(reinterpret_cast<const uint8_t*>(line),n);
}
}
void usb_link_tick(const PowerStatus& power,const UsbProgress& progress) {
    observed_power=power;
    const bool mounted=tud_mounted();
    if(have_mount&&previous_mount&&!mounted)remember(last_unmount,"mounted_to_unmounted",mounted,progress);
    have_mount=true;previous_mount=mounted;
    const auto action=policy.tick(millis(),reliable_source(power),power.source==PowerSource::Usb,mounted,progress.active);
    // No ESP.restart, USB teardown, or logging from USB callbacks. The main
    // loop and charger hold continue while only the USB pull-up is changed.
    if(action==UsbLinkAction::Detach) {
        const bool ok=tud_disconnect();++detach_requests;
        remember(last_detach,usb_link_reason_text(policy.reason()),mounted,progress,ok);
    } else if(action==UsbLinkAction::Attach) {
        const bool ok=tud_connect();++attach_requests;
        remember(last_attach,usb_link_reason_text(policy.reason()),mounted,progress,ok);
    }
}
bool usb_link_attached() {return policy.attached();}
const char* usb_pc_block_reason(const PowerStatus& p) {
    if(!policy.attached())return "policy_detached";
    if(!tud_mounted())return "not_mounted";
    if(!p.available||p.control_error||!p.charge_inhibited||p.charging_active||
       (p.faults_valid&&p.fault_current))return "power_hold_unverified";
    if(p.source!=PowerSource::Usb)return "external_power_unconfirmed";
    return nullptr;
}
void usb_link_note_abort(const char* reason,const UsbProgress& progress) {
    remember(last_abort,reason,tud_mounted(),progress);
    // Routine mode exit/idle disconnect cannot erase a failed active transfer.
    if(progress.active&&std::strcmp(reason,"pc_mode_exit")!=0){
        last_active_abort=last_abort;
#if defined(MYLO_USB_CDC_TX_NOTIFY_BYPASS) && MYLO_USB_CDC_TX_NOTIFY_BYPASS
        last_active_abort_tx=usb_tx_notify_counts();
#endif
    }
}
void usb_link_log_status() {
    Diagnostics.printf("USB_LINK mounted=%d suspended=%d detach_requests=%lu attach_requests=%lu log_dropped_bytes=%lu\n",
        tud_mounted(),tud_suspended(),static_cast<unsigned long>(detach_requests),static_cast<unsigned long>(attach_requests),static_cast<unsigned long>(Diagnostics.dropped()));
    log_trace("detach",last_detach);log_trace("attach",last_attach);
    log_trace("unmount",last_unmount);log_trace("pc_abort",last_abort);
    log_trace("active_abort",last_active_abort);
#if defined(MYLO_USB_CDC_TX_NOTIFY_BYPASS) && MYLO_USB_CDC_TX_NOTIFY_BYPASS
    // Manual diagnostic query only; never enqueue events from the TX callback.
    const auto tx=usb_tx_notify_counts();
    Diagnostics.printf("USB_TX_NOTIFY cdc0_bypassed=1 entered=%lu returned=%lu active_abort_seq=%lu active_abort_entered=%lu active_abort_returned=%lu\n",
        (unsigned long)tx.entered,(unsigned long)tx.returned,(unsigned long)last_active_abort.sequence,
        (unsigned long)last_active_abort_tx.entered,(unsigned long)last_active_abort_tx.returned);
#endif
}
}

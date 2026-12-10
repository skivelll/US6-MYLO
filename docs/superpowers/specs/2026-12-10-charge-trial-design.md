# Attended bounded charge trial

User explicitly requests charging development/configuration/test, leaving the
battery connected and enclosure unchanged. No further battery information is
available. Pack label: LSA5034503.7V1000mAh; user supplied a generic seller
reply for another800mAh variant recommending4.2V CC/CV and0.16–0.24A. This
does not certify the actual pack. Use a deliberately limited engineering trial,
not a claimed validated full-charge profile or unattended production charger.

## Trial profile and boundary

Fixed128mA CC limit,4096mV CV target,64mA precharge and64mA termination.
SY6970 codes: REG04=02; REG05=00; REG06=(old&03)|40; REG08=00 (zeroIRcomp,
zeroVclamp,dieTREG60C). Input limit500mA; preserve otherREG00 bits and reject
HIZ/OTG. Enable termination and preserve enabled12h safety timer; watchdog
remains disabled because expiry restores unsafe defaults rather than CHG0.
All configuration whileCHG0, full readback before enablingCHG1 LAST.

Explicit start only after fresh plausible BAT node3200..4050mV, USB4500..5500mV,
identity/chargehold verified, nofault/OTG, enabled hardware safety timer. These
are trial prerequisites, not battery-presence detection or a measured cell
temperature. NTC is a fixed divider; TREG is chip temperature only.

Software deadline120s. Startup, reset, USB reattachment and BOOTwake must never
restart a trial. Stop on deadline, user stop, USB loss, fault, stale/unavailable
ADC/I2C, configuration drift or controller termination. A stopped test latches
its reason. Any failure attemptsCHG0; do not claim verified stop if readback
fails. No PMU reset, OTG or BATFET shipping commands.

Additional diagnostic abort at fresh post-enableBAT>=4144mV (target+48mV).
This threshold can stop early and is not a certified overvoltage protector.
Every completed post-enable conversion must decode to validBAT and validUSB;
an ADC rail or OTG transition ends the trial. An inherited busyADC conversion
must finish before a newly requested post-enable conversion; benign busy/input
detection can wait only within the bounded5s first-sample grace.

IMPORTANT:120s is an application deadline, not an independent hardware cutoff.
If the MCU hangs or I2C stop fails, charging may continue at the programmed
profile. PMUPOR can restore factory defaults. First trial is attended; user
must unplugUSB if UI freezes, unexpected heat occurs, or stop cannot be verified.
No batteryJST cycling or case changes. Do not perform a POR experiment.

REG12 current has50mA steps.128mA is a LIMIT, never a claim of exactly measured
128mA; do not apply the IC's high-current accuracy figure to this low current.
Two minutes at this limit is only about4.3mAh nominal, so the5%-step estimate
may not change. Controller completion at4096mV is not100% battery SOC.

## Software interfaces

PowerControl adds start_charge_test(now),stop_charge_test(now),
charge_test_active(),verified_control(). Default remains the old charge hold.
PowerStatus adds charge_test_active,charge_test_remaining_ms,charge_test_result;
result enumNone/Running/UserStopped/Completed/Expired/Prerequisite/IoError/
ConfigChanged/UsbLost/Fault/Stale/AdcTimeout and a user-facing text helper.
Separate verified charge control from actual hold_verified: enabled charging
must not be mislabeled as held or automatically shown as control_error.

Board adapter permits only additional trial configuration registers/values,
logs configuration/current/deadline/result, and exposes fixed start/stop.
Main permits only fixed serial commandsg=start ands=stop, alongsidei=status.
Refuse start while capture/transfer/scan or unsuitable power. No arbitrary
register-write command. BOOT sleep stops the trial first and requires verified
CHG0/WD0; successfulstop may retain fresh voltage but never oldchargecurrent.

Append a dedicated charge page to shared UI; start/stop explicit, no auto-start
on page entry. Show source,BATnode,measured current(ifvalid),phase,remainingtime,
fixed limits and result. Returning from page does not silently cancel a running
trial. Failedcontrol instructs USB unplug, not fragilebatteryconnector removal.
Simulator uses explicitly synthetic trial states; normalHostBackend has noPMU.
Start and stop input intent must remain fixed across press/release even if the
trial expires while a pointer is held. A stop gesture cannot start a new trial.

## Verification and acceptance

Portable tests cover write order, all readbacks/failures, startprerequisites,
voltage/current validity, deadline/wrap, USB/fault/stale/drift and noresume.
Build both firmwaretargets and full UI; inspect actual framebuffer. Independent
register/lifecycle review before upload. Upload defaults tohold, verify
readback, then run exactly one attended trial and collect real current/phase,
fault and CHG0/WD0 at stop. User reports heat qualitatively; no numeric cell
temperature or full charging/autonomy accuracy is inferred.

Source: https://wiki.lilygo.cc/datasheet/AN_SY6970.pdf (REG00/03..08/0B..14,
charging profile, watchdog default reset, battery monitor); V1.2 schematic
and existing logs underE:/US6CAM/hardware/power_20261209/.

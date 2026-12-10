# Attended charge trial implementation plan

> **For agentic workers:** Execute scoped tasks and independently review before hardware enable.

**Goal:** Configure and verify an attended low-current charging trial without
unplugging the battery or changing the case.
**Architecture:** Extend the portable PMU controller with a latched bounded trial,
keep defaultchargehold, expose fixed board start/stop and a sharedUI page.
**Tech Stack:** C++17, ArduinoESP322.0.14/IDF4.4, SY6970, LVGL8.3.11.
**Spec:** docs/superpowers/specs/2026-12-10-charge-trial-design.md

## Global constraints
- Fixed128mA/4096mV trial120s; precharge64/termination64/TREG60die; no claim of
  exactpackprofile, hardware120s cutoff, fullcharge or cell-temperature sensing.
- Defaulthold, no autoresume, noPMUPOR/OTG/ship/case changes/JSTcycling.
- Readback complete profile underCHG0 beforeCHG1; stop errors remain errors.
- User can unplugUSB as manualfailstop; firsttrialattended.

## Review focus
- Partialwrite/NACK/readbackmismatch cannot enable charge or claim stopped.
- ActiveCHG must not be mistaken for failedhold by model/board/UI.
- Old ADCcurrent must not be relabeled as new charging current afterstart.
- Deadline/USB/fault/drift stops must be latched, including acrossmilliswrap.
- Sleep/boot/capture/UI transitions must not leave an unrequested active trial.

## Task1: Portable controller
- [x] Add fixed trial API/status enum, verifiedcontrol distinction and tests.
- [x] Verify orderedprofile writes/readback, failstop and defaultbehavior.
- [x] Run fullhostsuite; preserve previously passing chargehold tests.

## Task2: Board/main/UI integration
- [x] Whitelist fixedprofile register writes; fixed start/stop board APIs/logs.
- [x] Main serialg/s and BOOTstop-before-sleep, no arbitraryPMUwrites.
- [x] ChargeUI start/stop/phase/current/remaining/result, no passiveautostart.
- [x] ActualUI selftests/screenshots; build bothfirmwaretargets.

## Task3: Review, upload and attended test
- [x] Independentreview, resolve materialissues, preserve exactimage/hash.
- [x] Verifyexistinghold; uploadwithpackON+USB, confirmdefaultCHG0/WD0.
- [x] Explain manualUSBfailstop; run one120s trial with freshrealmeasurements.
- [x] Verify automatic/userstopCHG0 and faultstatus; collect qualitativeheat.
- [x] Recordlimitedacceptance and unresolvedfullcharge/sleepcurrent/thermaltests.

Evidence: docs/HARDWARE_ACCEPTANCE.json; local hardware/power_20261209/charge_trial_report_20261210.json.

# BOOT sleep/wake implementation plan

> **For agentic workers:** Implement task-by-task and independently review the final lifecycle.

**Goal:** Confirm the green-marked button asGPIO0 and implement BOOT hold2s,
release-to-deep-sleep, BOOT press-to-wake on the actual V1.2.
**Architecture:** Portable debounced gesture policy, board sleep adapter, small
main-loop integration. Preserve RTC clock validity only across verified deep
sleep wake, storage ownership, peripheral shutdown order and existing PMU hold.
**Tech Stack:** C++17, Arduino ESP32 2.0.14/IDF4.4, LVGL8.3.11.
**Spec:** docs/superpowers/specs/2026-12-10-power-lifecycle-design.md; user's
explicit10December instruction to program/upload BOOT sleep/wake supersedes
the earlier monitored-standby-first choice for the final implementation.

## Global constraints
- No enclosure/STL changes, external SW4 access, charger enable or PMU reset.
- User declines fragile battery-JST cycling: leave pack connected, switchON,
  USB connected; verifyhold before/afterflash and beforedeep sleep.
- ManualBOOTonly; no automatic sleep or shutter-remapping in this change.
- BOOT is inputGPIO0, never driven. ArmEXT0LOW and verifyESP_OK; wait for
  debounced release; consume wake press. Keep programming/recovery available.
- Refuse unsafe sleep rather than dropping active captures/transfers/audio.
- No claims of zero residual drain, runtime, or continuous PMU supervision asleep.

## Review focus
- Presses held at startup and release debounce cannot immediately re-sleep.
- Busy state changes cannot produce delayed unexpected shutdown.
- No sleep with owned USBMSC, Wi-Fi transfer/scan, held frame, focus/capture/save
  or unverified/stale/faulted power control.
- Hold release onwake must not pulse enabled amp/camera/backlight.
- Preserve valid date flags only for actualdeep-sleepEXT0wake; retain NVSsettings.

## Task1: Confirm button (probe)
- [x] AddGPIO0read-only edge/status logs; buildmain and preserve exact probe.
- [x] Identifyserialboard, readfreshhold, uploadprobe withhashverification.
- [x] User presses/releases greenbuttononce; requireGPIO0down/up inSerial.

## Task2: Implement lifecycle
- [x] PortableBootButton begin/tick events and tests:35msdebounce,2shold,
  stable-release request, startup/wake guard, unsafe gesture cancellation,wrap.
- [x] Safe idle-only audio shutdown in board_audio; refuse outstanding audio.
- [x] Board sleep adapter: RTC pullupGPIO0, armwake beforeteardown, verify
  power again, stopcamera/clock,display/backlight,audio/radios/SD; holdpins.
- [x] Restore safe levels before releasing pinholds onwake; restoreRTCdate
  flags only for matching reset/wake; main logs boot/wake/BOOTevents.
- [x] Failures before teardown leaveUI; teardown failure restoresperipherals
  or restarts with an explicit RTC diagnostic reason, never enters unknownsleep.

## Task3: Verify and install
- [x] Runhosttests, bothfirmwarebuilds, relevantUIregression; independent review.
- [x] Preserve image/hash; uploadfinal; confirmfreshADC/hold and normalruntime.
- [x] UserholdBOOT2s/release; confirm hold_ready log, darkscreen and disappearance ofUSB; laterDEEPSLEEPwake confirms entry.
- [x] UserpressBOOT/release; confirmEXT0/DEEPSLEEPboot and workingUI/touch.
- [x] Recordexact scope/limitations, sourcecommit and installed/preparedhashes.

Current result: probeGPIO0down/up confirmed, finalimagee0f69d96...uploaded,
120hosttests and2PIOtargets passed. Userconfirmed screenOFFafterhold.
Wake passed onUSB+pack: SerialDEEPSLEEP/EXT0sequence1 and userUI/touch confirmed.
Additional battery-only cycle passed per user observation: working after
wake,3840mV/~55%; no new Serial reset/wake measurement withoutUSB. Review fixes applied: USB-source guard for final
CDCdrain, clear stale date-needs-setting, retained software-abort reason,
same-core idle audio shutdown. No case/PMUprofile changes.

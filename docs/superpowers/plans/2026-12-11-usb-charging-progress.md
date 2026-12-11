# Progress — automatic USB charging

Base:e30f79d. User requests autoUSB, clear indication, charging screenoff;
128mA/4096mV unchanged, battery connected, no case changes. Previous long tests
closed by user after2x30min; no further hourlong completion trial requested.

-Core agent added PowerControl USB mode and UsbCharging service; normal12h bound,
 diagnostic30min; all hold/readback/fault/ADC stops, latched completion/error/pause.
-UI agent completed regularstate/pause/resume UI and LVGLtests/screenshots.
-Root integrated boardpolicy, seriali/p/v/s, BOOT displaydark whileUSB awake,
 shortBOOTwake, input suppression, batterytransition sleep/faultvisiblefallback.
-Sleep agent added10s timer probe before sleep_restore. Readonly, holds retained,
 confirmednoUSB+CHG0/WD0 resleeps, USB startsdark; failuresvisible. FrameworkUSB
 initialization still precedes setup; periodic standby cost is unmeasured.
-Independent review found synchronous SD/JPEG/HTTP work can starve5s ADC checks.
 Fix:nested verified chargehold around media/capture/entiretransfer with fresh
 automatic resume only if priorauto; userpause/fault/completion preserved.
-Core agent finishing media tests and12h budget preservation across auto resume.
-Hardware baselineCOM5 responds, old8e060a9b image heldCHG0, BAT3964mV, fault00.
 Baseline monitor root:E:/US6CAM/hardware/power_20261209/usb_charging_baseline_20261211.
-Fullhost/PIO and flash/hardware tests pending. Do not claim installed yet.

Ruling:screenoffUSB is supervised awake mode, not MCU deep sleep.
Ruling:USB start from batterydeep requires timed probing due no wiredPMUinterrupt;
 measure standby later, no claim of unchanged storage lifetime.
Ruling:pause during long media rather than move unprotected sharedWire to a task.

Completed:150 fullhost tests, LVGL selftest/screenshots, bothPIO builds PASS.
Image63bd532bae6f40751c5d033e2bc05c488623f40fad9569bca638dda11f484156,
1453632bytes, application flashhashverified. Real autostart100mA, verifiedpause
andresume, USBdarkmode current100mA/fresh/fault00, shortBOOT UI/touch confirmed.
PhysicalUSBremoved whiledark, user observed no screenflash for>15s; USBreturned
withoutBOOT/RST, bootc5a37c2d reset8/TIMER4 timer_usb_wake1 dark1 current100mA;
shortBOOT thenrestoredUI/touch confirmed. USB andbattery remainconnected.
Currentnormalcharging active. Evidence:hardware/power_20261209/usb_charging_20261211/report.json.
Notverified:realcontrollercompletion, celltemperature, standbycurrent/periodicprobe cost.

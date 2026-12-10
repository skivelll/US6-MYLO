# Power controls and standby in the closed case

## User context and evidence

User has no further battery information. Supplied a seller reply under the same
listing for a DIFFERENT800mAh variant: generic CC/CV4.2V, recommended0.16–0.24A,
up to0.4A, and generic TP4056/PCM advice. Record as user-provided background,
not an exact LSA5034501000mAh datasheet. Do not ask for more battery information.
No charging settings were changed or charging enabled by receiving that text.
The existing board already contains SY6970; a second charger is unnecessary.

User wants to operate the camera without opening the enclosure and avoid
discharge while unused. On10December user supplied a photograph with blue
marking at RESET and green marking at presumed BOOT. The photograph alone does
did not prove the electrical identity alone. A read-only probe subsequently
loggedGPIO0down/up after the user pressed that button, confirming BOOT.
No further button photograph or label reading is requested.

User EXPLICITLY REJECTED any enclosure change, new opening, external actuator,
or external access to SW4. This supersedes the earlier mechanical proposal.
Keep the existing case and shutter operation. Investigate BOOT-only software
off/wake; do not claim complete electrical disconnection or zero storage drain.

## Verified constraints

- V1.2 schematic: SW1 to ESP32 EN (reset), SW2 to GPIO0 (BOOT), SW3/KEY1
  to GPIO17 (application shutter), SW4 controls external Q3 battery path.
- GPIO17 is RTC-capable in the pinned ESP-IDF4.4 SDK; deep-sleep wake via
  EXT0 LOW is possible. Touch interruptGPIO47 is not RTC-capable for EXT0/EXT1.
- SY6970 /QON and INT are not connected on V1.2. BATFET shipping-off cuts SYS
  and cannot be exited by the existing GPIO17 shutter. USB or a separately
  engineered /QON connection can restore PMU output. Do not bridge /QON to a
  GPIO/button without electrical design; unpowered3.3V can be backfed.
- RST resets the MCU immediately and cannot provide orderly software shutdown.
  BOOT/GPIO0 can be read by running firmware, but remains a boot strap: any
  proposed power/wake binding must preserve programming and boot behavior.
- Deep sleep stops the periodic charger-hold validation. PMU POR can restore
  factory charge settings independently of the sleeping MCU. No claim of
  continuously monitored charge hold while deep asleep.
- SW4 OFF cuts the intended battery-to-system path but does not disconnect
  USB and is not full bidirectional isolation of the charger (Q3 body diode).
- Regulators, touch, camera supplies and PMU can retain residual drain. No
  whole-device standby-current or storage-duration measurement exists.

## BOOT-only implementation and verification

Target: dedicated BOOT/GPIO0 long press requests orderly software off, then
deep sleep with a verified BOOT wake path. GPIO0 is RTC-capable, but is also a
strapping input. Preserve ROM download recovery and test wake/release handling
before relying on this as the only accessible power control.

Physical-access condition: a software assignment does not make an internal
BOOT button accessible through a closed case. The existing printed shutter
actuator reaches GPIO17, not necessarily BOOT. If BOOT is inaccessible, BOOT-only
control cannot satisfy closed-case operation. Using long press on the existing
external shutter while preserving short-press capture is a software-only
alternative; do not declare physical BOOT access established by the new photo.

The user then explicitly authorized BOOT deep sleep and upload. A logging-only
probe confirmedGPIO0 first; the final firmware now implements deep sleep.
The earlier monitored-standby-first proposal is superseded for this task.

- This version is manual BOOT-only: no auto-dimming, automatic sleep or
  GPIO17-shutter reassignment was introduced.
- Preserve GPIO17 shutter behavior. Dedicated BOOT hold2s requests software off;
  show a release prompt, enter after debounced release. Wake press is consumed
  until release, so it does not immediately re-enter sleep. RESET stays reset.
- Probe verified the green-marked button pulls GPIO0 low in the running app.
  No pin is driven as an output. A BOOT held during hardware reset/power-up can
  select download mode; include recovery and accidental-press handling.
- Never enter standby while recording/capturing, owning USB MSC, transferring
  Wi-Fi files, playing/queuing audio, or when power hold is stale/unverified.
  Reject the request explicitly; do not perform delayed unexpected shutdown.
- Finish filesystem work; stop camera/XCLK and set GPIO4 PWDN HIGH; set BL46
  LOW and call ST7789 displayOff; stop audio safely and set shared EN18 HIGH;
  stop radios. Keep IR-cut16 stableLOW, touch in a recoverable state and PMU
  hold rechecked immediately before entry. PMU polling stops during deep sleep
  and resumes after app startup; do not claim continuous supervision asleep.
  Reinitialize the affected peripherals on wake.
- Deep sleep is implemented with RTC GPIO0 wake and release guards. Real
  standby current, touch recovery after wake and PMU behavior on new USB
  insertion while asleep are separate hardware acceptance observations.

No exterior SW4 control will be designed or added. Existing CAD/STLs remain
unchanged by this work. The hidden switch is not the normal storage workflow.
With software-only off, standby leakage plus battery self-discharge can drain
the pack during storage. Deep sleep cannot stop peripheral/PMU leakage. A
software low-voltage response is useful but cannot eliminate ongoing leakage
after the MCU sleeps. The pack protection threshold/behavior is unverified.
If voltage becomes too low to boot, USB charging/recovery will be required;
its behavior is a separate charging acceptance test, not established now.

Measure residual battery drain of the WHOLE BOARD using suitable instrumentation
before specifying storage duration. Illustrative upper-bound arithmetic only
for a nominal full1000mAh pack: at1mA about1000h/42days, at5mA about200h/8days,
at10mA about100h/4days. These are NOT measured device currents or predicted
autonomy and omit self-discharge, usable-capacity limits and temperature.
Do not instruct a novice to insert a meter in series without an isolated
measurement adapter and correct fused range.

## Alternatives and deferred work

Deep sleep alone cannot guarantee negligible full-board current and suspends
charge supervision. PMU shipping-off alone loses ordinary-button wake. A new
power latch or /QON circuit could improve storage/wake, but entails hardware
redesign, which is outside the current constraint of an unchanged case and
existing buttons. Mechanical switch access was rejected by the user and is
not an active fallback proposal.

Charging remains a separate task: software charge-profile support, readback,
fault handling, controlled observation, and residual POR/default behavior must
be addressed without presenting a generic reply for800mAh as certification for
the actual1000mAh pack. No additional battery-data request is pending.

Sources:
- V1.2 local schematic: E:/US6CAM/us6-cam/references/manufacturer/project/T-CameraPlus-S3_V1.2_20240417.pdf
- https://wiki.lilygo.cc/datasheet/AN_SY6970.pdf
- https://docs.espressif.com/projects/esp-idf/en/v4.4.6/esp32s3/api-reference/system/sleep_modes.html
- https://docs.espressif.com/projects/esp-idf/en/v4.4.6/esp32s3/api-reference/peripherals/gpio.html
- https://docs.espressif.com/projects/esptool/en/release-v4/esp32s3/advanced-topics/boot-mode-selection.html
- Pinned firmware/board_pins.h, src/power_control.cpp and Arduino_ST7789.cpp.

Independent read-only hardware/lifecycle reviews confirmed the /QON, RTCwake,
residual-drain and charge-supervision constraints. Probe and final firmware were
uploaded with flash hash verification. Final imagee0f69d96...passed120hosttests
andbothPIOtargets. User confirmed dark screen after hold and workingUI/touch
afterBOOTwake. Serial confirmedreset8/DEEPSLEEP,wakeup2/EXT0,sequence1,
ext0_wakeup1,camera1,freshADC,hold1,fault00. This test hadUSB+pack attached.
A standalone battery-only cycle was then repeated: user confirmed operation
afterwake and displayed3840mV/~55%. This is user observation, not an additional
Serial reset/wake-reason measurement or a standby-current/capacity test.
No new PMU setting, sleep-current measurement or case modification was performed.

# Power controls and standby in the closed case

## User context and evidence

User has no further battery information. Supplied a seller reply under the same
listing for a DIFFERENT800mAh variant: generic CC/CV4.2V, recommended0.16–0.24A,
up to0.4A, and generic TP4056/PCM advice. Record as user-provided background,
not an exact LSA5034501000mAh datasheet. Do not ask for more battery information.
No charging settings were changed or charging enabled by receiving that text.
The existing board already contains SY6970; a second charger is unnecessary.

User wants to operate the camera without opening the enclosure and avoid
discharge while unused. Also reports two board buttons described as power
on/off, but cannot read the markings. The identity of the currently inactive
button is unresolved; request a close photograph before assigning its role.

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

## Selected first implementation approach (not yet implemented)

Use monitored standby before enabling deep sleep. It keeps power_tick running
at the existing250ms cadence while disabling the expensive peripheral loads.
This preserves charge-hold supervision during initial power development.

- After60s idle dim the backlight; after120s request standby. Timers are an
  implementation choice and need user-experience verification, not agreed cell
  limits. Disable automatic standby in diagnostics builds.
- Short application-button press captures on RELEASE, so long press does not
  accidentally create a photo. Hold2s requests standby; show a release prompt,
  enter after debounced release. Wake press is consumed until release.
- If the spare button proves to be BOOT, evaluate it as a dedicated standby
  control; if RST, retain reset behavior and use the application button.
- Never enter standby while recording/capturing, owning USB MSC, transferring
  Wi-Fi files, playing/queuing audio, or when power hold is stale/unverified.
  Reject the request explicitly; do not perform delayed unexpected shutdown.
- Finish filesystem work; stop camera/XCLK and set GPIO4 PWDN HIGH; set BL46
  LOW and call ST7789 displayOff; stop audio safely and set shared EN18 HIGH;
  stop radios. Keep IR-cut16 stableLOW, touch in a recoverable state and PMU
  polling active. Reinitialize the affected peripherals on wake.
- Deep sleep is a later measured optimization with verified GPIO wake/hold,
  button-release handling, touch recovery and PMU behavior on USB insertion.

For storage use the existing SW4 through an EXTERNAL MECHANICAL actuator or
accessible recessed slot in the enclosure. No extra switching electronics are
needed. The reviewed R4.2 source has explicit USB/SD cuts and service access;
it does not establish a verified external SW4 actuator. Add/verify that feature
against the actual assembled board before declaring the case ready. Existing
STLs were not modified in this design step. Measure residual battery drain in
standby and storage-off with suitable instrumentation before claiming battery
life. Do not instruct a novice to insert a meter in series without an isolated
measurement adapter and correct fused range.

## Alternatives and deferred work

Deep sleep alone cannot guarantee negligible full-board current and suspends
charge supervision. PMU shipping-off alone loses ordinary-button wake. A new
power latch or /QON circuit could improve storage/wake, but entails hardware
redesign. Mechanical access plus monitored standby is the least intrusive
first solution for this prototype.

Charging remains a separate task: software charge-profile support, readback,
fault handling, controlled observation, and residual POR/default behavior must
be addressed without presenting a generic reply for800mAh as certification for
the actual1000mAh pack. No additional battery-data request is pending.

Sources:
- V1.2 local schematic: E:/US6CAM/us6-cam/references/manufacturer/project/T-CameraPlus-S3_V1.2_20240417.pdf
- https://wiki.lilygo.cc/datasheet/AN_SY6970.pdf
- https://docs.espressif.com/projects/esp-idf/en/v4.4.6/esp32s3/api-reference/system/sleep_modes.html
- Pinned firmware/board_pins.h, src/power_control.cpp and Arduino_ST7789.cpp.

Independent read-only hardware and lifecycle reviews confirmed the /QON,
GPIO17, residual-drain and charge-supervision constraints. No firmware upload,
new PMU write, sleep-current measurement or case modification was performed.

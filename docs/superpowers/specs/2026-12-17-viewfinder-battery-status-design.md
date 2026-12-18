# Viewfinder battery status design

## Intent

Keep the battery estimate visible in the camera viewfinder both on battery and
while USB power is connected. A separate USB badge should remain visible for as
long as the device detects USB, including while charging is paused or complete.
When SY6970 reports charge completion, charging must be stopped; the displayed
voltage-based percentage remains an estimate and is not a charge-stop condition.

## Approaches

- **Estimate from the BAT-node voltage on USB (chosen):** the percentage can
  update while connected and is available even after a USB-first boot. It is a
  rough estimate: BAT-node voltage is not guaranteed to equal cell voltage and
  may be elevated during charging.
- **Hold the last battery-only estimate:** avoids deriving a percentage from
  USB BAT-node voltage, but the value becomes stale during charging and is
  unavailable after a USB-first boot.
- **Hide the percentage on USB:** avoids a potentially misleading estimate but
  conflicts with the requested always-visible percentage.

For charge completion, use the SY6970 completion status (chosen), not the
viewfinder estimate reaching 100%. The controller status is the existing charge
completion signal; the voltage-based estimate is not a measurement of state of
charge.

## Design

Use the existing voltage-based estimate for fresh valid BAT-node samples from
either source. Keep the `~` prefix to communicate that this is approximate; show
`--%` when the reading is stale, unavailable, or invalid. The low-voltage
warning remains battery-only. Keep charge-current/voltage settings and voltage
thresholds unchanged; controller-reported completion is the charge-stop event.

On the 240×240 viewfinder, show two compact, left-aligned chips at the top:

```text
[ ~55% ] [ USB ]
```

The percentage chip stays visible. The USB chip appears and stays visible while
the power source is USB, regardless of the viewfinder panel timeout or charging
state. An error may change its warning color without removing the USB label.

When USB charging reaches the controller's verified `UsbChargeState::Complete`,
replace the percentage text in the left viewfinder chip with
`Аккумулятор заряжен`. Use a wider left chip for this message and keep the
separate `USB` chip on its right. Show the completion message only while valid
USB power is detected; after USB removal, return the left chip to the
approximate percentage or `--%` when the estimate is unavailable. The display
message is driven by controller completion, never by the estimated percentage
reaching 100%.

## Verification

Update the battery-monitor tests for USB BAT-node samples, retain tests proving
that faults and stale measurements invalidate the estimate, and extend the UI
simulator checks for the always-visible percentage and persistent USB badge.
Verify with charge-controller and USB-policy tests that SY6970 completion
disables and verifies charging, remains latched without an automatic retry on
the same USB connection, and is independent of the displayed percentage. Run
the host tests, UI simulator/build, and firmware build.

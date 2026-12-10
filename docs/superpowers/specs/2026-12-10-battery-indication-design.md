# Battery indication without further hardware tests

User requests continuing battery/charge indication development while deferring
the USB/brownout investigation until recurrence. Existing charge hold remains.

Add an advisory for sustained low measured battery voltage, not a fuel gauge.
No percentage, runtime estimate, charger profile, shutdown or new PMU writes.
The existing valid battery-only measurement is the authority; a USB BAT-node
reading must never become a battery-level indication.

Implementation choice: a portable `BatteryMonitor` decorates `PowerStatus` with
`BatteryWarning::{Unknown,None,Low}`. Low means <=3500mV continuously for10s;
clear at >=3650mV continuously for5s. These are provisional UI thresholds,
not verified cell limits or brownout protection. Intermediate values retain
the current state and cancel pending transitions. Invalid/stale data, USB,
control error or current fault reset to Unknown. A polling gap >3000ms clears
the prior state and starts a new debounce from the current valid sample. Unsigned milliseconds
handle wrap. Normal means only that the warning has not triggered.

Board status/log and UI consume the same monitor result. UI shows a low
voltage warning in the power page and highlights the header voltage; preserve
capture/storage status and all buttons. Current faults must be visible with
higher priority than a routine hold notice. Verified charge current, when
available in future, may be shown; configured current is never actual current.

Simulator adds an explicitly synthetic `--power-demo` screen with keyboard
scenarios for battery, sustained low, USB hold, charging, complete, fault,
missing telemetry and control error. Ordinary simulator keeps unknown hardware
power. Self-tests exercise transitions and label cleanup with screenshots.

Alternatives considered: voltage-to-percent conversion would imply unmeasured
capacity; physical discharge calibration is deferred. A voltage-only display
already exists but gives no persistent-low advisory. The chosen addition is
useful and testable offline. User already requested autonomous execution.

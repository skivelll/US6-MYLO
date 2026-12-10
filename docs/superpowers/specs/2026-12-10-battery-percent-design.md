# Approximate battery percentage

User asks for battery percentage and followed the measurement steps. Reported
board voltage3840mV while battery powered, then meter3860mV on unplugged pack.
This is a sanity comparison under different loads, not a calibration: no20mV
offset is applied. USB and battery remain unplugged after the meter check.

Extend BatteryMonitor with an explicitly approximate, provisional voltage-based
estimate. This supersedes the earlier no-percentage scope for this addition.
No new hardware test of brownout, charging profile, PMU write, shutdown, runtime
prediction or persisted SOC is authorized by this estimate.

Use11 generic OCV points from Analog Devices Application Note4189, Table1,
0..100% by10%, rounded to millivolts:
3306,3687,3741,3775,3793,3821,3884,3945,4008,4086,4177.
Linear interpolation between points, clamp0..100, round to5% increments. This
cell is not characterized, and active-load voltage is not relaxed OCV. Treat
the result only as an approximate UI estimate, never a verified remaining
capacity. The point at100% is not a charging-complete signal or charge target.

First eligible sample initializes the estimate. A movement to one side of the
displayed percentage must persist10s. Adjacent candidates on that same side
keep the timer; commit the candidate closest to the displayed value that the
whole window supports (minimum when rising, maximum when falling). Returning
to the displayed value cancels the window; crossing to its opposite side
starts a new one. This avoids an indefinitely frozen old estimate under jitter.
Use elapsed milliseconds, not refresh counts. Validity matches the existing
monitor (valid battery-only ADC, no control error/current fault). Invalid data,
USB or a polling gap >3000ms clears old estimates and transition timers; next
valid sample starts anew. Historical fault alone does not block estimates.

PowerStatus exposes `battery_percent_valid` and `battery_percent`. Monitor
exposes `estimate_valid()` and `estimated_percent()`. The board decorates the
status and adds a diagnostic record. UI uses ASCII `~` (the bundled font has no
approximately-equal glyph): `~55%` in the header and voltage plus `~55%` on the
power page, with an explicit voltage-estimate note. Fault/low-warning priority
and capture status remain. USB/unknown never display an old percentage.

Synthetic demo and tests use the same monitor. Ordinary simulator has no battery
telemetry. Sources:
- https://www.analog.com/en/resources/design-notes/characterizing-a-lithiumion-li-cell-for-use-with-an-opencircuitvoltage-ocv-based-fuel-gauge.html
- Cross-check of11-point default: https://raw.githubusercontent.com/zephyrproject-rtos/zephyr/main/include/zephyr/dt-bindings/battery/battery.h

Alternatives: linear voltage scaling ignores the curve; a calibrated gauge
requires cell characterization or dedicated gauging hardware. The selected
lookup is a provisional software estimate under the user's request to continue.
